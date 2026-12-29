// Part of NfpWorker.cpp (included there, inside namespace nest): no-fit polygons of pairs and
// inner-fit polygons of sheets, computed once and cached.

// =============================================================================
// getOuterNfp
// =============================================================================

namespace {

constexpr double kNfpScale = 10000000;

/// Two parts on the grid of Clipper2, the second one mirrored through its origin.
struct ScaledPair {
    Clipper2Lib::Path64 a;
    Clipper2Lib::Path64 negative_b;

    ScaledPair(const NFP& A, const NFP& B)
        : a(ClipperUtil::ScaleUpPaths(A, kNfpScale)),
          negative_b(ClipperUtil::ScaleUpPaths(B, kNfpScale)) {
        for (auto& p : negative_b) {
            p.x *= -1;
            p.y *= -1;
        }
    }

    /// MUST be MinkowskiSum(A, -B) (pattern=A, path=-B), matching the C# engine. Swapping the
    /// arguments is commutative for convex parts but produces a WRONG loop decomposition for
    /// CONCAVE parts (Clipper sweeps `pattern` along `path`), which caused overlapping placements.
    Clipper2Lib::Paths64 loops() const {
        return minkowskiNfpLoops(a, negative_b);
    }
};

/// The no-fit polygon of a pair from the loops of its Minkowski sum, or null. `areas`: of the
/// loops,
/// above 0 for CCW.
///
/// Primary outer = the largest CCW loop. A concave NFP is often MULTI-REGION: keep EVERY other loop
/// too — CCW loops are additional forbidden lobes (forbiddenLobe=true), CW loops are holes/pockets
/// where B fits.
/// With the largest loop only, parts could be placed inside a lobe that is missing
/// (exactly on top of an identical part).
std::shared_ptr<NFP> nfpOfLoops(
    const Clipper2Lib::Paths64& loops,
    const std::vector<double>& areas,
    const ScaledPair& pair,
    const Point& origin
) {
    if (loops.empty())
        return nullptr;

    const size_t primary = std::max_element(areas.begin(), areas.end()) - areas.begin();

    if (loops[primary].size() < 3)
        return nullptr;

    const auto ring = [&](size_t i) {
        auto r = std::make_shared<NFP>(NfpWorker::toNestCoordinates(loops[i], kNfpScale));

        for (auto& p : r->Points) {
            p.x += origin.x;
            p.y += origin.y;
        }

        return r;
    };
    auto nfp = ring(primary);

    for (size_t i = 0; i < loops.size(); i++) {
        if (i == primary || loops[i].size() < 3)
            continue;

        // CW loop = either a genuine NFP hole (pocket where B fits without overlap)
        // or the deep-overlap interior ARTIFACT of the quad-union sweep. Validate by
        // actually testing overlap; drop artifacts (their area stays covered by the
        // outer loop's fill).
        Clipper2Lib::Point64 inside;
        const bool forbidden = areas[i] > 0;

        if (!forbidden && (!interiorPointOf(loops[i], inside) ||
                              !isGenuineNfpHole(pair.a, pair.negative_b, inside)))
            continue;

        nfp->children.push_back(ring(i));
        nfp->children.back()->forbiddenLobe = forbidden;
    }

    return nfp;
}

/// The no-fit polygon of A and B, both without holes.
std::shared_ptr<NFP> minkowskiNfp(const NFP& A, const NFP& B) {
    const ScaledPair pair(A, B);
    const auto loops = pair.loops();
    std::vector<double> areas;

    for (const auto& loop : loops)
        areas.push_back(-GeometryUtil::polygonArea(NfpWorker::toNestCoordinates(loop, kNfpScale)));

    return nfpOfLoops(
        loops,
        areas,
        pair,
        B[0]
    );
}

} // namespace

std::shared_ptr<NFP> NfpWorker::getOuterNfp(NFP& A, NFP& B, int type) {
    profCount(kPairLookups);
    bool handled = false;
    auto sym = symmetricOuterNfp(A, B, handled);

    if (handled)
        return sym;

    DbCacheKey key;
    key.A = A.source;
    key.B = B.source;
    key.ARotation = A.Rotation;
    key.BRotation = B.Rotation;
    const auto known = window->db->find(key);

    if (!known.empty())
        return known.front();

    // With holes: outline sweep + inner-fit of each hole. Without: via Clipper2, like the C#
    // engine.
    const auto nfp =
        SymmetricNfp || !A.children.empty() ? computeOuterNfp(A, B) : minkowskiNfp(A, B);

    if (!nfp || nfp->Length() == 0)
        return nullptr;

    if (A.source.has_value() && B.source.has_value()) {
        key.nfp = {nfp};

        if (window->db->insert(key))
            Work += pairWork(A.length(), B.length());
    }

    return nfp;
}

// =============================================================================
// Symmetric pair-NFP cache (see NfpWorker.h)
// =============================================================================

void NfpWorker::registerSources(const std::vector<std::shared_ptr<NFP>>& unrotatedParts) {
    std::lock_guard<std::mutex> lock(*cacheMutex_);

    for (auto& p : unrotatedParts) {
        if (!p || !p->source.has_value())
            continue;

        if (sourceGeom.count(*p->source))
            continue;

        // Geometry only (points + hole children); a private copy, never mutated afterwards.
        auto g = std::make_shared<NFP>(rotatePolygon(*p, 0.0f));
        g->source = p->source;
        sourceGeom[*p->source] = g;
    }
}

std::shared_ptr<NFP> NfpWorker::computeOuterNfp(NFP& A, NFP& B) {
    const ScaledPair pair(A, B);
    const auto loops = pair.loops();
    callCounter++;
    std::vector<double> areas;

    for (const auto& loop : loops)
        areas.push_back(Clipper2Lib::Area(loop));

    auto nfp = nfpOfLoops(
        loops,
        areas,
        pair,
        B[0]
    );

    if (!nfp)
        return nullptr;

    // Holes of A: B may also lie inside a hole (part-in-part). Positions = inner-fit polygon of
    // the hole, same construction thenIterate uses.
    if (!A.children.empty()) {
        static const NestConfig holeConfig; // getInnerNfp reads it only for holes OF the hole
        auto bb = GeometryUtil::getPolygonBounds(B);

        for (auto& hole : A.children) {
            if (!hole || hole->length() < 3)
                continue;

            auto hb = GeometryUtil::getPolygonBounds(*hole);

            if (!(hb.width > bb.width && hb.height > bb.height))
                continue;

            NFP h;
            h.Points = hole->Points;
            auto inner = getInnerNfp(
                h,
                B,
                1,
                holeConfig
            );

            for (auto& c : inner) {
                if (!c || c->length() < 3)
                    continue;

                c->forbiddenLobe = false;
                nfp->children.push_back(c);
            }
        }
    }

    return nfp;
}

std::shared_ptr<NFP> NfpWorker::baseOuterNfp(int sourceA, int sourceB, float relDegrees) {
    DbCacheKey key;
    key.A = sourceA;
    key.B = sourceB;
    key.ARotation = 0;
    key.BRotation = relDegrees;
    key.Type = 2; // base entries: own key space
    auto hit = window->db->find(key);

    if (!hit.empty())
        return hit.front();

    std::shared_ptr<NFP> ga;
    std::shared_ptr<NFP> gb;
    {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        auto ia = sourceGeom.find(sourceA);
        auto ib = sourceGeom.find(sourceB);

        if (ia == sourceGeom.end() || ib == sourceGeom.end())
            return nullptr;

        ga = ia->second;
        gb = ib->second;
    }
    NFP A = rotatePolygon(*ga, 0.0f);
    NFP B = rotatePolygon(*gb, relDegrees);
    B.children.clear();
    std::shared_ptr<NFP> nfp;
    {
        ProfTimer pt(prof(5));
        profCount(kPairComputed);
        nfp = computeOuterNfp(A, B);
    }

    if (!nfp)
        return nullptr;

    key.nfp = {nfp};

    if (window->db->insert(key))
        Work += pairWork(A.length(), B.length()); // once, whoever came first

    // return the cached instance (another thread may have inserted first: identical content)
    hit = window->db->find(key);

    if (hit.empty())
        return nfp;

    return hit.front();
}

namespace {
/// Angle from a to b, between 0 and 360.
inline float rel360(float b, float a) {
    float r = b - a; // exact for lattice angles

    if (r < 0)
        r += 360.0f;

    if (r >= 360.0f)
        r -= 360.0f;

    return r;
}

/// Out = s * R(deg) * p + (ox, oy), s = -1 for the point reflection of a swapped pair.
std::shared_ptr<NFP> transformNfp(
    const NFP& base,
    float deg,
    bool negate,
    double ox,
    double oy
) {
    const double ang = deg * PI / 180.0;
    double c = std::cos(ang);
    double sn = std::sin(ang);

    // quarter turns exactly (cos/sin of k*90 are not exact in floating point)
    if (deg == 0.0f) {
        c = 1;
        sn = 0;
    } else if (deg == 90.0f) {
        c = 0;
        sn = 1;
    } else if (deg == 180.0f) {
        c = -1;
        sn = 0;
    } else if (deg == 270.0f) {
        c = 0;
        sn = -1;
    }

    if (negate) {
        c = -c;
        sn = -sn;
    }

    auto apply = [&](const NFP& in, NFP& out) {
        out.Points.resize(in.Points.size());

        for (size_t i = 0; i < in.Points.size(); i++) {
            const double x = in.Points[i].x;
            const double y = in.Points[i].y;
            out.Points[i] = Point(x * c - y * sn + ox, x * sn + y * c + oy);
        }

        out.forbiddenLobe = in.forbiddenLobe;
    };
    auto out = std::make_shared<NFP>();
    apply(base, *out);
    out->children.reserve(base.children.size());

    for (auto& ch : base.children) {
        auto oc = std::make_shared<NFP>();
        apply(*ch, *oc);
        out->children.push_back(oc);
    }

    return out;
}
}

std::shared_ptr<NFP> NfpWorker::symmetricOuterNfp(NFP& A, NFP& B, bool& handled) {
    handled = false;

    if (!SymmetricNfp || !A.source.has_value() || !B.source.has_value())
        return nullptr;

    const float a = A.Rotation;
    const float b = B.Rotation;

    if (!latticeAngle(a) || !latticeAngle(b) || A.length() < 3 || B.length() < 3)
        return nullptr;

    const int sa = *A.source;
    const int sb = *B.source;
    const bool holeFree = A.children.empty() && B.children.empty();
    const float rel = rel360(b, a);
    const bool swap = holeFree && (sa > sb || (sa == sb && rel > 180.0f));
    std::shared_ptr<NFP> base;

    if (swap)
        base = baseOuterNfp(sb, sa, rel360(a, b));
    else
        base = baseOuterNfp(sa, sb, rel);

    if (!base)
        return nullptr; // sources not registered: the caller computes the pair

    handled = true;

    if (!swap && a == 0.0f)
        return base;

    profCount(kPairTransforms);

    if (!swap)
        return transformNfp(
            *base,
            a,
            false,
            0,
            0
        );

    // stored(B@b, A@a) = R(b) * base is the locus of A[0] around B; the locus of B[0] around A is
    // its point reflection moved by the two reference vertices.
    return transformNfp(
        *base,
        b,
        true,
        A[0].x + B[0].x,
        A[0].y + B[0].y
    );
}

void NfpWorker::prewarmSymmetric(const std::vector<PairRequest>& requests) {
    struct Base {
        int a;
        int b;
        float rel;
    };

    std::vector<Base> todo;
    std::unordered_set<uint64_t> seen;

    for (auto& r : requests) {
        if (!latticeAngle(r.rotA) || !latticeAngle(r.rotB))
            continue;

        const float rel = rel360(r.rotB, r.rotA);
        const bool swap =
            r.holeFree && (r.sourceA > r.sourceB || (r.sourceA == r.sourceB && rel > 180.0f));
        Base bs;

        if (swap)
            bs = Base{r.sourceB, r.sourceA, rel360(r.rotA, r.rotB)};
        else
            bs = Base{r.sourceA, r.sourceB, rel};

        if (!seen
                .insert(makeProcessKey(
                    bs.a,
                    bs.b,
                    0.0f,
                    bs.rel
                ))
                .second)
            continue;

        DbCacheKey key;
        key.A = bs.a;
        key.B = bs.b;
        key.ARotation = 0;
        key.BRotation = bs.rel;
        key.Type = 2;

        if (window->db->has(key))
            continue;

        todo.push_back(bs);
    }

    if (todo.empty())
        return;

    if (WorkEnd > 0) { // more than the limit leaves: the layout computes the pairs it comes to
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        const auto points = [&](int source) {
            auto it = sourceGeom.find(source);

            if (it == sourceGeom.end())
                return 0;

            return it->second->length();
        };
        long long needed = Work;

        for (const Base& t : todo)
            needed += pairWork(points(t.a), points(t.b));

        if (needed > WorkEnd)
            return;
    }

    std::atomic<int> next{0};
    const int n = static_cast<int>(todo.size());
    auto worker = [&]() {
        for (;;) {
            int i = next.fetch_add(1);

            if (i >= n || aborted())
                break;

            baseOuterNfp(todo[i].a, todo[i].b, todo[i].rel);
        }
    };
    const int nthreads = std::max(1, std::min(maxThreads(), n));
    std::vector<std::thread> threads;

    for (int t = 1; t < nthreads; t++)
        threads.emplace_back(worker);

    worker();

    for (auto& t : threads)
        t.join();
}

// =============================================================================
// getInnerNfp
// =============================================================================

namespace {

/// Convex hull of the sums {h - b} of all vertices, by Andrew's monotone chain. Empty when it has
/// no area.
Clipper2Lib::Path64 hullOfDifferences(
    const Clipper2Lib::Path64& hole, const Clipper2Lib::Path64& part
) {
    using Clipper2Lib::Point64;

    std::vector<Point64> sums;
    sums.reserve(hole.size() * part.size());

    for (const auto& h : hole)
        for (const auto& b : part)
            sums.push_back(Point64(h.x - b.x, h.y - b.y));

    std::sort(sums.begin(), sums.end(), [](const Point64& a, const Point64& b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    sums.erase(
        std::unique(
            sums.begin(), sums.end(),
            [](const Point64& a, const Point64& b) {
                return a.x == b.x && a.y == b.y;
            }
        ),
        sums.end()
    );
    const int n = static_cast<int>(sums.size());

    if (n < 3)
        return {};

    const auto cross = [](const Point64& o, const Point64& a, const Point64& b) {
        return static_cast<double>(a.x - o.x) * static_cast<double>(b.y - o.y) -
               static_cast<double>(a.y - o.y) * static_cast<double>(b.x - o.x);
    };
    Clipper2Lib::Path64 hull(2 * n);
    int k = 0;
    const auto add = [&](const Point64& p, int least) {
        while (k >= least && cross(hull[k - 2], hull[k - 1], p) <= 0)
            k--;

        hull[k++] = p;
    };

    for (int j = 0; j < n; j++)
        add(sums[j], 2);

    const int upper = k + 1;

    for (int j = n - 2; j >= 0; j--)
        add(sums[j], upper);

    hull.resize(k - 1);

    return hull;
}

/// True when the ring never turns the other way.
bool isConvex(const Clipper2Lib::Path64& ring) {
    const size_t n = ring.size();
    bool left = false;
    bool right = false;

    for (size_t i = 0; i < n; i++) {
        const double turn =
            Clipper2Lib::CrossProduct(ring[i], ring[(i + 1) % n], ring[(i + 2) % n]);
        left = left || turn > 0;
        right = right || turn < 0;
    }

    return !(left && right);
}

/// The positions of the part at which it overlaps a hole of the sheet: the Minkowski sum H (+)
/// (-B).
///
/// The zone is inflated by spacing to compensate for the reference-point displacement between
/// offset-adjusted and original polygons: the placement computes positions for expanded parts, but
/// the original parts are drawn, which shifts them by up to spacing/2*sqrt(2) at polygon corners.
Clipper2Lib::Paths64 zoneOfHole(
    const Clipper2Lib::Path64& hole, const Clipper2Lib::Path64& part, const NestConfig& config
) {
    Clipper2Lib::Paths64 zone;

    if (config.exactVoids) {
        // Correct for NON-CONVEX voids (stone fractures), where the convex hull excludes usable
        // material.
        Clipper2Lib::Path64 turned;

        for (const auto& b : part)
            turned.push_back(Clipper2Lib::Point64(-b.x, -b.y));

        // Only the OUTER (positive-area) loops. MinkowskiSum with opposite-winding
        // inputs can emit spurious interior holes; left in, they would open a gap in the zone
        // and let a part drop into the void. Filling every hole only ever over-excludes.
        for (auto& loop : Clipper2Lib::MinkowskiSum(hole, turned, true))
            if (Clipper2Lib::Area(loop) > 0)
                zone.push_back(std::move(loop));
    } else if (isConvex(hole) && isConvex(part)) {
        zone.push_back(hullOfDifferences(hole, part));
    } else {
        // Here the hull would be too large: a part with an inner corner could never lie round a
        // corner of the hole.
        Clipper2Lib::Path64 turned;

        for (const auto& b : part)
            turned.push_back(Clipper2Lib::Point64(-b.x, -b.y));

        zone = minkowskiNfpLoops(hole, turned);
    }

    if (zone.empty() || zone[0].empty())
        return {};

    if (config.spacing > 0) {
        Clipper2Lib::ClipperOffset offset;
        offset.AddPaths(zone, Clipper2Lib::JoinType::Miter, Clipper2Lib::EndType::Polygon);
        Clipper2Lib::Paths64 inflated;
        offset.Execute(config.spacing * kNfpScale, inflated);

        if (!inflated.empty())
            return inflated;
    }

    // As wide a step as the outline of the sheet is moved by; snapOntoSheet takes it back.
    if (config.exactFit)
        return Clipper2Lib::InflatePaths(
            zone,
            -kNfpScale / config.clipperScale,
            Clipper2Lib::JoinType::Miter,
            Clipper2Lib::EndType::Polygon
        );

    return zone;
}

/// `region`, the positions of the part B on a sheet, without those at which it lies on a hole of
/// the sheet.
std::vector<std::shared_ptr<NFP>> withoutHoles(
    const std::vector<std::shared_ptr<NFP>>& region,
    const std::vector<std::shared_ptr<NFP>>& holes,
    const NFP& B,
    const NestConfig& config
) {
    const auto part = ClipperUtil::ScaleUpPaths(B, kNfpScale);
    Clipper2Lib::Paths64 left;

    for (const auto& loop : region)
        left.push_back(
            ClipperUtil::ScaleUpPathsShifted(
                *loop,
                kNfpScale,
                -B[0].x,
                -B[0].y
            )
        );

    for (const auto& hole : holes) {
        const auto zone = zoneOfHole(ClipperUtil::ScaleUpPaths(*hole, kNfpScale), part, config);

        if (zone.empty() || zone[0].empty())
            continue;

        Clipper2Lib::Clipper64 clipper;
        clipper.AddSubject(left);
        clipper.AddClip(zone);
        Clipper2Lib::Paths64 result;
        clipper.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, result);
        left = result;
    }

    std::vector<std::shared_ptr<NFP>> out;

    for (const auto& path : left) {
        if (path.empty())
            continue;

        out.push_back(std::make_shared<NFP>());

        for (const auto& p : path)
            out.back()->AddPoint(Point(
                static_cast<double>(p.x) / kNfpScale + B[0].x,
                static_cast<double>(p.y) / kNfpScale + B[0].y
            ));
    }

    return out;
}

} // namespace

std::vector<std::shared_ptr<NFP>> NfpWorker::getInnerNfp(
    NFP& A,
    NFP& B,
    int type,
    const NestConfig& config
) {
    // Inner-fit entries have a Type of their own. Sheet and part `source` numbering both start
    // at 0, so without it the key (sheet0, partJ, 0, rot) COLLIDES with the outer pair-NFP key
    // (part0@0°, partJ@rot) — whichever inserted first poisoned the other (wrong feasible regions /
    // lost placements). 4, 5: the widened regions of exactFit, kept apart.
    int found;

    if (config.exactFit)
        found = 4;
    else
        found = 1;

    int no_place;

    if (config.exactFit)
        no_place = 5;
    else
        no_place = 3;

    const bool cached = A.source.has_value() && B.source.has_value();
    DbCacheKey key;
    key.A = A.source;
    key.B = B.source;
    key.ARotation = 0;
    key.BRotation = B.Rotation;

    if (cached) {
        key.Type = found;
        const auto known = window->db->find(key, true);

        // Return CLONES, not the cached objects: callers (nfpToClipperCoordinates) reverse the
        // winding in place. Sharing the cached object would corrupt it under concurrent placeParts
        // (parallel population) and is the contract the cache documents ("callers clone before
        // modifying"). The clone is cheap (a handful of inner NFPs per part).
        if (!known.empty())
            return cloneNfp(known, true);

        // A part that does not fit the sheet at this angle has no inner-fit polygon. That answer is
        // remembered too: every placement step, sheet and candidate of the population asks again.
        key.Type = no_place;

        if (window->db->has(key))
            return {};
    }

    std::vector<std::shared_ptr<NFP>> region;
    {
        ProfTimer pt(prof(4));
        profCount(kInnerComputed);
        region = clipperInnerFit(A, B, config.exactFit ? 1.0 / config.clipperScale : 0.0);
    }

    if (!region.empty() && !A.children.empty())
        region = withoutHoles(
            region,
            A.children,
            B,
            config
        );

    if (cached) {
        if (region.empty())
            key.Type = no_place;
        else
            key.Type = found;

        key.nfp = region;
        window->db->insert(key, true);
    }

    return region;
}

NfpPair NfpWorker::process(NfpPair pair) {
    auto A = rotatePolygon(*pair.A, pair.ARotation);
    auto B = rotatePolygon(*pair.B, pair.BRotation);
    pair.A = nullptr;
    pair.B = nullptr;
    pair.nfp = nullptr;

    if (SymmetricNfp) {
        A.source = pair.Asource;
        B.source = pair.Bsource;
        pair.nfp = computeOuterNfp(A, B);
    }

    if (pair.nfp)
        return pair;

    pair.nfp = minkowskiNfp(A, B);

    if (pair.nfp && std::getenv("NFP_DUMP_PAIR") != nullptr) {
        const NFP& nfp = *pair.nfp;
        std::cerr << "[NFP_DUMP_PAIR] (" << pair.Asource << "," << pair.Bsource << ","
                  << pair.ARotation << "," << pair.BRotation << ") " << nfp.length()
                  << " pts, area=" << GeometryUtil::polygonArea(nfp) << ":";

        for (int i = 0; i < nfp.length(); i++)
            std::cerr << " " << nfp[i].x << "," << nfp[i].y;

        std::cerr << "\n";
    }

    return pair;
}

// =============================================================================
// NfpCache / dbCache implementation
// =============================================================================

NfpCache::NfpCache() {
    db = std::make_unique<dbCache>(this);
}

NfpCache::NfpCache(NfpCache&& other) noexcept
    : nfpCache(std::move(other.nfpCache)), db(std::move(other.db)) {
    if (db)
        db->setWindow(this);
}

NfpCache& NfpCache::operator=(NfpCache&& other) noexcept {
    if (this != &other) {
        nfpCache = std::move(other.nfpCache);
        db = std::move(other.db);

        if (db)
            db->setWindow(this);
    }

    return *this;
}

uint64_t dbCache::getKey(const DbCacheKey& obj) const {
    uint64_t k = 0;
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.A.value_or(-1) + 1)));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.B.value_or(-1) + 1)));
    k = hashCombine(
        k, static_cast<uint64_t>(
               static_cast<uint32_t>(static_cast<int32_t>(std::round(obj.ARotation * 10000)))
           )
    );
    k = hashCombine(
        k, static_cast<uint64_t>(
               static_cast<uint32_t>(static_cast<int32_t>(std::round(obj.BRotation * 10000)))
           )
    );
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.Type)));

    return k;
}

bool dbCache::has(const DbCacheKey& obj) {
    std::shared_lock<std::shared_mutex> lock(lockobj);
    auto key = getKey(obj);

    return window->nfpCache.count(key) > 0;
}

bool dbCache::insert(const DbCacheKey& obj, bool inner) {
    auto key = getKey(obj);
    std::unique_lock<std::shared_mutex> lock(lockobj);

    if (window->nfpCache.count(key))
        return false;

    window->nfpCache[key] = NfpWorker::cloneNfp(obj.nfp, inner);

    return true;
}

std::vector<std::shared_ptr<NFP>> dbCache::find(const DbCacheKey& obj, bool inner) {
    std::shared_lock<std::shared_mutex> lock(lockobj);
    auto key = getKey(obj);
    auto it = window->nfpCache.find(key);

    if (it != window->nfpCache.end()) {
        return it->second; // Return cached shared_ptrs directly — callers clone before modifying
    }

    return {};
}
