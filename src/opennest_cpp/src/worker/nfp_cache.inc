// Part of NfpWorker.cpp (included there, inside namespace nest): no-fit polygons of pairs and inner-fit polygons of sheets, computed once and cached.

// =============================================================================
// NFP computation — Process2 (Boost.Polygon Minkowski via direct call)
// =============================================================================

std::vector<std::shared_ptr<NFP>> NfpWorker::Process2(NFP& A, NFP& B, int type) {
    uint64_t key = makeProcessKey(A.source.value_or(-1), B.source.value_or(-1), A.Rotation, B.Rotation);

    bool cacheAllow = type != 1;
    {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        if (cacheAllow && cacheProcess.count(key)) {
            return cacheProcess[key];
        }
    }

    // Flatten A points
    std::vector<double> aa;
    aa.reserve(A.Points.size() * 2);
    for (auto& pt : A.Points) {
        aa.push_back(pt.x);
        aa.push_back(pt.y);
    }

    // Flatten B points
    std::vector<double> bb;
    bb.reserve(B.Points.size() * 2);
    for (auto& pt : B.Points) {
        bb.push_back(pt.x);
        bb.push_back(pt.y);
    }

    // Flatten hole points
    std::vector<std::vector<double>> holes;
    holes.reserve(A.children.size());
    for (auto& child : A.children) {
        std::vector<double> holePts;
        holePts.reserve(child->Points.size() * 2);
        for (auto& pt : child->Points) {
            holePts.push_back(pt.x);
            holePts.push_back(pt.y);
        }
        holes.push_back(std::move(holePts));
    }

    // Compute Minkowski convolution using Clipper2-based implementation
    auto convResult = MinkowskiConvolution::compute(aa, holes, bb);

    callCounter++;

    // Convert result to NFP. The convolution can return SEVERAL outer loops (multi-region
    // concave NFP). The old code concatenated them into one self-intersecting ring; instead
    // keep the largest as the primary outer and the rest as forbiddenLobe children.
    auto ret = std::make_shared<NFP>();
    {
        std::vector<std::shared_ptr<NFP>> outers;
        outers.reserve(convResult.outerPaths.size());
        for (const auto& outerPath : convResult.outerPaths) {
            auto o = std::make_shared<NFP>();
            o->Points.reserve(outerPath.size() / 2);
            for (size_t i = 0; i + 1 < outerPath.size(); i += 2) {
                o->AddPoint(Point(outerPath[i], outerPath[i + 1]));
            }
            if (o->length() >= 3) outers.push_back(o);
        }
        size_t primary = 0;
        double bestArea = -1;
        for (size_t i = 0; i < outers.size(); i++) {
            double a = std::fabs(GeometryUtil::polygonArea(*outers[i]));
            if (a > bestArea) { bestArea = a; primary = i; }
        }
        if (!outers.empty()) {
            ret->Points = outers[primary]->Points;
            for (size_t i = 0; i < outers.size(); i++) {
                if (i == primary) continue;
                outers[i]->forbiddenLobe = true;
                ret->children.push_back(outers[i]);
            }
        }
    }

    // Parse holes into NFP children
    ret->children.reserve(ret->children.size() + convResult.holes.size());
    for (const auto& holePath : convResult.holes) {
        auto child = std::make_shared<NFP>();
        child->Points.reserve(holePath.size() / 2);
        for (size_t i = 0; i + 1 < holePath.size(); i += 2) {
            child->AddPoint(Point(holePath[i], holePath[i + 1]));
        }
        ret->children.push_back(child);
    }

    std::vector<std::shared_ptr<NFP>> res = {ret};
    if (cacheAllow) {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        cacheProcess[key] = res;
    }
    return res;
}


// =============================================================================
// getOuterNfp
// =============================================================================

std::shared_ptr<NFP> NfpWorker::getOuterNfp(NFP& A, NFP& B, int type, bool inside) {
    std::vector<std::shared_ptr<NFP>> nfp;
    profCount(kPairLookups);

    if (!inside) {
        bool handled = false;
        auto sym = symmetricOuterNfp(A, B, handled);
        if (handled) return sym;
    }

    DbCacheKey cacheKey;
    cacheKey.A = A.source;
    cacheKey.B = B.source;
    cacheKey.ARotation = A.Rotation;
    cacheKey.BRotation = B.Rotation;

    auto doc = window.db->find(cacheKey);
    if (!doc.empty()) {
        return doc.front();
    }

    // not found in cache
    auto fromPieces = !inside && SymmetricNfp ? pairNfp(A, B) : nullptr;
    bool useClipper = !fromPieces && !inside && A.children.empty();
    if (fromPieces) {
        nfp = {fromPieces};
    } else if (!inside && !A.children.empty() && !LegacyNfp) {
        // Part with holes: outline sweep + inner-fit of each hole, both with Clipper (the Boost
        // convolution with holes is kept for faithful mode only: it can crash or return slivers).
        auto exact = computeOuterNfp(A, B);
        if (exact) nfp = {exact};
    } else
    if (!useClipper) {
        nfp = Process2(A, B, type);
        // Part WITH holes: if the Boost convolution returned a degenerate outer loop, fall back to
        // the Clipper2 outer NFP below. It ignores A's holes (no part-in-part pocket for this pair)
        // which is conservative — never an overlap.
        if (!inside && !outerNfpPlausible(nfp, A, B)) {
            nfp.clear();
            useClipper = true;
        }
    }
    if (useClipper) {
        // Outer NFP (no holes) via Clipper2 Minkowski sum. This matches the C# engine's split
        // (Clipper for the no-holes path, Boost.Polygon only for the holes/inner path) and is the
        // correct, well-tested boundary selection for concave parts — routing this through the Boost
        // convolution with a largest-area loop pick produced wrong boundaries (overlaps) on curved parts.
        auto Ac = ClipperUtil::ScaleUpPaths(A, 10000000);
        auto Bc = ClipperUtil::ScaleUpPaths(B, 10000000);
        for (auto& pt : Bc) {
            pt.x *= -1;
            pt.y *= -1;
        }
        // MUST be MinkowskiSum(A, -B) (pattern=A, path=-B), matching the C# engine. Swapping the
        // arguments is commutative for convex parts but produces a WRONG loop decomposition for
        // CONCAVE parts (Clipper sweeps `pattern` along `path`), which caused overlapping placements.
        auto solution = minkowskiNfpLoops(Ac, Bc);

        // Keep ALL loops (multi-region concave NFP): primary = largest CCW loop, other
        // CCW loops = forbidden lobes, CW loops = holes/pockets. See process() — same fix.
        std::shared_ptr<NFP> clipperNfpResult;
        std::optional<double> largestAreaVal;
        int primaryIdx = -1;
        for (size_t i = 0; i < solution.size(); i++) {
            NFP n = toNestCoordinates(solution[i], 10000000);
            double sarea = GeometryUtil::polygonArea(n);
            if (!largestAreaVal.has_value() || *largestAreaVal > sarea) {
                clipperNfpResult = std::make_shared<NFP>(n);
                largestAreaVal = sarea;
                primaryIdx = static_cast<int>(i);
            }
        }
        if (!clipperNfpResult) return nullptr;
        for (size_t i = 0; i < solution.size(); i++) {
            if (static_cast<int>(i) == primaryIdx) continue;
            auto child = std::make_shared<NFP>(toNestCoordinates(solution[i], 10000000));
            if (child->length() < 3) continue;
            if (GeometryUtil::polygonArea(*child) < 0) {
                child->forbiddenLobe = true;   // extra forbidden region — always keep
            } else {
                // CW loop: keep only genuine pockets, drop deep-overlap artifacts
                // (see process() — identical reasoning).
                Clipper2Lib::Point64 ip;
                if (!interiorPointOf(solution[i], ip) || !isGenuineNfpHole(Ac, Bc, ip)) continue;
            }
            clipperNfpResult->children.push_back(child);
        }

        for (int i = 0; i < clipperNfpResult->length(); i++) {
            (*clipperNfpResult)[i].x += B[0].x;
            (*clipperNfpResult)[i].y += B[0].y;
        }
        for (auto& child : clipperNfpResult->children) {
            for (int j = 0; j < child->length(); j++) {
                (*child)[j].x += B[0].x;
                (*child)[j].y += B[0].y;
            }
        }

        auto wrapper = std::make_shared<NFP>();
        wrapper->Points = clipperNfpResult->Points;
        wrapper->children = clipperNfpResult->children;
        nfp = {wrapper};
    }

    if (nfp.empty()) return nullptr;

    auto nfps = nfp.front();
    if (!nfps || nfps->Length() == 0) return nullptr;

    if (!inside && A.source.has_value() && B.source.has_value()) {
        DbCacheKey doc2;
        doc2.A = A.source.value();
        doc2.B = B.source.value();
        doc2.ARotation = A.Rotation;
        doc2.BRotation = B.Rotation;
        doc2.nfp = nfp;
        window.db->insert(doc2);
    }

    return nfps;
}


// =============================================================================
// Symmetric pair-NFP cache (see NfpWorker.h)
// =============================================================================

void NfpWorker::registerSources(const std::vector<std::shared_ptr<NFP>>& unrotatedParts) {
    std::lock_guard<std::mutex> lock(*cacheMutex_);
    for (auto& p : unrotatedParts) {
        if (!p || !p->source.has_value()) continue;
        if (sourceGeom.count(*p->source)) continue;
        // Geometry only (points + hole children); a private copy, never mutated afterwards.
        auto g = std::make_shared<NFP>(rotatePolygon(*p, 0.0f));
        g->source = p->source;
        sourceGeom[*p->source] = g;
        auto pieces = std::make_shared<std::vector<std::vector<int>>>();
        if (ConvexNfp && convexdecomp::decompose(g->Points, *pieces)) sourcePieces[*p->source] = pieces;
    }
}

std::shared_ptr<NFP> NfpWorker::computeOuterNfp(NFP& A, NFP& B,
                                                const std::vector<std::vector<int>>* piecesA,
                                                const std::vector<std::vector<int>>* piecesB) {
    auto Ac = ClipperUtil::ScaleUpPaths(A, 10000000);
    auto Bc = ClipperUtil::ScaleUpPaths(B, 10000000);
    for (auto& pt : Bc) { pt.x *= -1; pt.y *= -1; }
    Clipper2Lib::Paths64 solution;
    bool fromPieces = false;
    if (piecesA && piecesB && !piecesA->empty() && !piecesB->empty()) {
        // Edge budget of the two constructions: every pair of pieces contributes |Pa| + |Qb| edges,
        // the sweep 4 edges per vertex pair.
        size_t va = 0, vb = 0;
        for (auto& pc : *piecesA) va += pc.size();
        for (auto& pc : *piecesB) vb += pc.size();
        const double pieceEdges = static_cast<double>(va) * piecesB->size() + static_cast<double>(vb) * piecesA->size();
        const double sweepEdges = 4.0 * Ac.size() * Bc.size();
        if (pieceEdges < 0.6 * sweepEdges) {
            std::vector<Clipper2Lib::Path64> ha, hb;
            ha.reserve(piecesA->size());
            hb.reserve(piecesB->size());
            for (auto& pc : *piecesA) {
                Clipper2Lib::Path64 q;
                q.reserve(pc.size());
                for (int idx : pc) q.push_back(Ac[idx]);
                q = convexdecomp::hull(std::move(q));
                if (q.size() >= 3) ha.push_back(std::move(q));
            }
            for (auto& pc : *piecesB) {
                Clipper2Lib::Path64 q;
                q.reserve(pc.size());
                for (int idx : pc) q.push_back(Bc[idx]);
                q = convexdecomp::hull(std::move(q));
                if (q.size() >= 3) hb.push_back(std::move(q));
            }
            // Union in two levels: one piece of A against all of B first (their sums overlap in a
            // chain, not all at once), then the per-piece results. A single union of all pair sums
            // has to resolve every mutual crossing, which is quadratic in the number of pairs.
            // Every group is a region with its own holes, so two groups are always merged as
            // subject and clip: as one flat path list a hole of one would cancel the other's fill.
            std::vector<Clipper2Lib::Paths64> groups;
            bool ok = !ha.empty() && !hb.empty();
            for (auto& pa : ha) {
                Clipper2Lib::Paths64 sums;
                sums.reserve(hb.size());
                for (auto& pb : hb) sums.push_back(convexdecomp::minkowskiConvex(pa, pb));
                if (hb.size() == 1) { groups.push_back(std::move(sums)); continue; }
                Clipper2Lib::Clipper64 c;
                c.AddSubject(sums);                 // convex, positive: a flat list is right here
                Clipper2Lib::Paths64 part;
                if (!c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, part)) { ok = false; break; }
                groups.push_back(std::move(part));
            }
            // merge the per-piece results pairwise (a balanced tree keeps the operands small)
            while (ok && groups.size() > 1) {
                std::vector<Clipper2Lib::Paths64> next;
                for (size_t i = 0; i < groups.size(); i += 2) {
                    if (i + 1 == groups.size()) { next.push_back(std::move(groups[i])); break; }
                    Clipper2Lib::Clipper64 c;
                    c.AddSubject(groups[i]);
                    c.AddClip(groups[i + 1]);
                    Clipper2Lib::Paths64 out;
                    if (!c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, out)) { ok = false; break; }
                    next.push_back(std::move(out));
                }
                groups.swap(next);
            }
            if (ok && groups.size() == 1) solution = std::move(groups[0]);
            fromPieces = ok && !solution.empty();
            if (fromPieces) addVertexSumsOnBoundary(solution, Ac, Bc);
        }
    }
    // MinkowskiSum(A, -B), pattern = A (see process()): boundary sweep of the two outlines.
    if (!fromPieces) solution = minkowskiNfpLoops(Ac, Bc);
    callCounter++;

    int primary = -1;
    double best = 0;
    for (size_t i = 0; i < solution.size(); i++) {
        double a = Clipper2Lib::Area(solution[i]);
        if (primary < 0 || a > best) { best = a; primary = static_cast<int>(i); }
    }
    if (primary < 0 || solution[primary].size() < 3) return nullptr;
    auto nfp = std::make_shared<NFP>(toNestCoordinates(solution[primary], 10000000));
    for (size_t i = 0; i < solution.size(); i++) {
        if (static_cast<int>(i) == primary || solution[i].size() < 3) continue;
        auto child = std::make_shared<NFP>(toNestCoordinates(solution[i], 10000000));
        if (Clipper2Lib::Area(solution[i]) > 0) {
            child->forbiddenLobe = true;              // another forbidden region: always kept
        } else {
            // negative loop: a pocket where B fits, or the deep-overlap artifact of the sweep
            Clipper2Lib::Point64 ip;
            if (!interiorPointOf(solution[i], ip) || !isGenuineNfpHole(Ac, Bc, ip)) continue;
        }
        nfp->children.push_back(child);
    }
    const double bx = B[0].x, by = B[0].y;
    for (auto& pt : nfp->Points) { pt.x += bx; pt.y += by; }
    for (auto& child : nfp->children)
        for (auto& pt : child->Points) { pt.x += bx; pt.y += by; }

    // Holes of A: B may also lie inside a hole (part-in-part). Positions = inner-fit polygon of
    // the hole, same construction thenIterate uses.
    if (!A.children.empty()) {
        static const NestConfig holeConfig;      // getInnerNfp reads it only for holes OF the hole
        auto bb = GeometryUtil::getPolygonBounds(B);
        for (auto& hole : A.children) {
            if (!hole || hole->length() < 3) continue;
            auto hb = GeometryUtil::getPolygonBounds(*hole);
            if (!(hb.width > bb.width && hb.height > bb.height)) continue;
            NFP h;
            h.Points = hole->Points;
            auto inner = getInnerNfp(h, B, 1, holeConfig);
            for (auto& c : inner) {
                if (!c || c->length() < 3) continue;
                c->forbiddenLobe = false;
                nfp->children.push_back(c);
            }
        }
    }
    return nfp;
}

std::shared_ptr<NFP> NfpWorker::pairNfp(NFP& A, NFP& B) {
    if (!A.source.has_value() || !B.source.has_value()) return nullptr;
    std::shared_ptr<std::vector<std::vector<int>>> pa, pb;
    {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        auto usable = [&](const NFP& part) -> std::shared_ptr<std::vector<std::vector<int>>> {
            auto geom = sourceGeom.find(*part.source);
            auto found = sourcePieces.find(*part.source);
            if (geom == sourceGeom.end() || found == sourcePieces.end() || geom->second->length() != part.length()) return nullptr;
            return found->second;
        };
        pa = usable(A);
        pb = usable(B);
    }
    if (!pa || !pb) return nullptr;
    return computeOuterNfp(A, B, pa.get(), pb.get());
}

std::shared_ptr<NFP> NfpWorker::baseOuterNfp(int sourceA, int sourceB, float relDegrees) {
    DbCacheKey key;
    key.A = sourceA;
    key.B = sourceB;
    key.ARotation = 0;
    key.BRotation = relDegrees;
    key.Type = 2;                                     // base entries: own key space
    auto hit = window.db->find(key);
    if (!hit.empty()) return hit.front();

    std::shared_ptr<NFP> ga, gb;
    std::shared_ptr<std::vector<std::vector<int>>> pa, pb;
    {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        auto ia = sourceGeom.find(sourceA), ib = sourceGeom.find(sourceB);
        if (ia == sourceGeom.end() || ib == sourceGeom.end()) return nullptr;
        ga = ia->second;
        gb = ib->second;
        auto ja = sourcePieces.find(sourceA), jb = sourcePieces.find(sourceB);
        if (ja != sourcePieces.end() && jb != sourcePieces.end()) { pa = ja->second; pb = jb->second; }
    }
    NFP A = rotatePolygon(*ga, 0.0f);
    NFP B = rotatePolygon(*gb, relDegrees);
    B.children.clear();
    std::shared_ptr<NFP> nfp;
    {
        ProfTimer pt(prof(5));
        profCount(kPairComputed);
        nfp = computeOuterNfp(A, B, pa.get(), pb.get());
    }
    if (!nfp) return nullptr;
    key.nfp = {nfp};
    window.db->insert(key);
    // return the cached instance (another thread may have inserted first: identical content)
    hit = window.db->find(key);
    return hit.empty() ? nfp : hit.front();
}

namespace {
    inline float rel360(float b, float a) {
        float r = b - a;                              // exact for lattice angles
        if (r < 0) r += 360.0f;
        if (r >= 360.0f) r -= 360.0f;
        return r;
    }
    // out = s * R(deg) * p + (ox, oy), s = -1 for the point reflection of a swapped pair.
    std::shared_ptr<NFP> transformNfp(const NFP& base, float deg, bool negate, double ox, double oy) {
        const double ang = deg * M_PI / 180.0;
        double c = std::cos(ang), sn = std::sin(ang);
        // quarter turns exactly (cos/sin of k*90 are not exact in floating point)
        if (deg == 0.0f) { c = 1; sn = 0; }
        else if (deg == 90.0f) { c = 0; sn = 1; }
        else if (deg == 180.0f) { c = -1; sn = 0; }
        else if (deg == 270.0f) { c = 0; sn = -1; }
        if (negate) { c = -c; sn = -sn; }
        auto apply = [&](const NFP& in, NFP& out) {
            out.Points.resize(in.Points.size());
            for (size_t i = 0; i < in.Points.size(); i++) {
                const double x = in.Points[i].x, y = in.Points[i].y;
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
    if (!SymmetricNfp || !A.source.has_value() || !B.source.has_value()) return nullptr;
    const float a = A.Rotation, b = B.Rotation;
    if (!latticeAngle(a) || !latticeAngle(b) || A.length() < 3 || B.length() < 3) return nullptr;
    const int sa = *A.source, sb = *B.source;
    const bool holeFree = A.children.empty() && B.children.empty();
    const float rel = rel360(b, a);
    const bool swap = holeFree && (sa > sb || (sa == sb && rel > 180.0f));
    std::shared_ptr<NFP> base = swap ? baseOuterNfp(sb, sa, rel360(a, b)) : baseOuterNfp(sa, sb, rel);
    if (!base) return nullptr;                        // sources not registered: legacy path
    handled = true;
    if (!swap && a == 0.0f) return base;
    profCount(kPairTransforms);
    if (!swap) return transformNfp(*base, a, false, 0, 0);
    // stored(B@b, A@a) = R(b) * base is the locus of A[0] around B; the locus of B[0] around A is
    // its point reflection moved by the two reference vertices.
    return transformNfp(*base, b, true, A[0].x + B[0].x, A[0].y + B[0].y);
}

void NfpWorker::prewarmSymmetric(const std::vector<PairRequest>& requests) {
    struct Base { int a, b; float rel; };
    std::vector<Base> todo;
    std::unordered_set<uint64_t> seen;
    for (auto& r : requests) {
        if (!latticeAngle(r.rotA) || !latticeAngle(r.rotB)) continue;
        const float rel = rel360(r.rotB, r.rotA);
        const bool swap = r.holeFree && (r.sourceA > r.sourceB || (r.sourceA == r.sourceB && rel > 180.0f));
        Base bs = swap ? Base{r.sourceB, r.sourceA, rel360(r.rotA, r.rotB)} : Base{r.sourceA, r.sourceB, rel};
        if (!seen.insert(makeProcessKey(bs.a, bs.b, 0.0f, bs.rel)).second) continue;
        DbCacheKey key;
        key.A = bs.a; key.B = bs.b; key.ARotation = 0; key.BRotation = bs.rel; key.Type = 2;
        if (window.db->has(key)) continue;
        todo.push_back(bs);
    }
    if (todo.empty()) return;
    std::atomic<int> next{0};
    const int n = static_cast<int>(todo.size());
    auto worker = [&]() {
        for (;;) {
            int i = next.fetch_add(1);
            if (i >= n || aborted()) break;
            baseOuterNfp(todo[i].a, todo[i].b, todo[i].rel);
        }
    };
    const int nthreads = std::max(1, std::min(maxThreads(), n));
    std::vector<std::thread> threads;
    for (int t = 1; t < nthreads; t++) threads.emplace_back(worker);
    worker();
    for (auto& t : threads) t.join();
}

// =============================================================================
// getInnerNfp
// =============================================================================

std::vector<std::shared_ptr<NFP>> NfpWorker::getInnerNfp(NFP& A, NFP& B, int type, const NestConfig& config) {
    const bool rememberEmpty = !LegacyNfp && !config.faithful && A.source.has_value() && B.source.has_value();
    auto none = [&]() -> std::vector<std::shared_ptr<NFP>> {
        if (rememberEmpty) {
            DbCacheKey doc;
            doc.A = A.source.value();
            doc.B = B.source.value();
            doc.ARotation = 0;
            doc.BRotation = B.Rotation;
            doc.Type = config.exactFit ? 5 : 3;
            window.db->insert(doc, true);
        }
        return {};
    };
    if (A.source.has_value() && B.source.has_value()) {
        DbCacheKey cacheKey;
        cacheKey.A = A.source.value();
        cacheKey.B = B.source.value();
        cacheKey.ARotation = 0;
        cacheKey.BRotation = B.Rotation;
        // Type=1 marks INNER-fit entries. Sheet and part `source` numbering both start
        // at 0, so without the Type tag the IFP key (sheet0, partJ, 0, rot) COLLIDES
        // with the outer pair-NFP key (part0@0°, partJ@rot) — whichever inserted first
        // poisoned the other (wrong feasible regions / lost placements).
        cacheKey.Type = config.exactFit ? 4 : 1;      // 4, 5: the widened regions of exactFit, kept apart

        auto res = window.db->find(cacheKey, true);
        if (!res.empty()) {
            // Return CLONES, not the cached objects: callers (nfpToClipperCoordinates) reverse the
            // winding in place. Sharing the cached object would corrupt it under concurrent placeParts
            // (parallel population) and is the contract the cache documents ("callers clone before
            // modifying"). The clone is cheap (a handful of inner NFPs per part).
            return cloneNfp(res, true);
        }
        // A part that does not fit the sheet at this angle has no inner-fit polygon. That answer is
        // remembered too (Type 3): it used to be computed again at every placement step, on every
        // sheet, for every candidate of the population.
        cacheKey.Type = config.exactFit ? 5 : 3;
        if (rememberEmpty && window.db->has(cacheKey)) return {};
    }

    // Use the frame approach (matching original Boost-based algorithm):
    // 1. Create a bounding rectangle with A as its hole
    // 2. Compute the Minkowski convolution via Process2 → MinkowskiConvolution
    // 3. The children (holes) of the result are the IFP paths
    std::shared_ptr<NFP> nfpResult;
    if (LegacyNfp || config.faithful) {
        NFP frame = getFrame(A);
        nfpResult = getOuterNfp(frame, B, type, true);
    } else {
        ProfTimer pt(prof(4));
        profCount(kInnerComputed);
        nfpResult = std::make_shared<NFP>();
        nfpResult->children = clipperInnerFit(A, B, config.exactFit ? 1.0 / config.clipperScale : 0.0);
    }
    if (!nfpResult || nfpResult->children.empty()) {
        return none();
    }

    // For each hole in A, compute the forbidden zone and subtract from the IFP.
    // The forbidden zone is the Minkowski sum H ⊕ (-B): the set of reference
    // positions where part B overlaps hole H.
    //
    // We compute this as the convex hull of all pairwise vertex sums
    // {h - b : h ∈ H, b ∈ B}. For convex shapes this is exact; for non-convex
    // shapes it's conservative (slightly larger forbidden zone), which is safe.
    //
    // The forbidden zone is inflated by spacing to compensate for the reference-
    // point displacement between offset-adjusted and original polygons. The
    // placement algorithm computes positions for adjusted (expanded) parts, but
    // the SVG renders original parts, creating a shift of up to spacing/2*sqrt(2)
    // at polygon corners.
    if (!A.children.empty()) {
        double scale = MinkowskiConvolution::kScale;

        // Scale B to int64
        Clipper2Lib::Path64 bPath;
        bPath.reserve(B.length());
        for (int j = 0; j < B.length(); j++) {
            bPath.push_back(Clipper2Lib::Point64(
                static_cast<int64_t>(std::round(scale * B[j].x)),
                static_cast<int64_t>(std::round(scale * B[j].y))));
        }

        // Convert IFP children to int64 paths for kScale-precision operations
        Clipper2Lib::Paths64 ifpPaths;
        for (auto& child : nfpResult->children) {
            if (child->forbiddenLobe) continue;   // extra outer regions are not IFP loops
            Clipper2Lib::Path64 p;
            p.reserve(child->length());
            for (int j = 0; j < child->length(); j++) {
                p.push_back(Clipper2Lib::Point64(
                    static_cast<int64_t>(std::round(scale * ((*child)[j].x - B[0].x))),
                    static_cast<int64_t>(std::round(scale * ((*child)[j].y - B[0].y)))));
            }
            ifpPaths.push_back(std::move(p));
        }

        for (size_t i = 0; i < A.children.size(); i++) {
            auto& holeChild = *A.children[i];

            // Scale hole to int64
            Clipper2Lib::Path64 holePath;
            holePath.reserve(holeChild.length());
            for (int j = 0; j < holeChild.length(); j++) {
                holePath.push_back(Clipper2Lib::Point64(
                    static_cast<int64_t>(std::round(scale * holeChild[j].x)),
                    static_cast<int64_t>(std::round(scale * holeChild[j].y))));
            }

            // Forbidden zone = the Minkowski sum H (+) (-B): the reference positions where B overlaps H.
            Clipper2Lib::Paths64 forbiddenZone;
            if (config.exactVoids) {
                // EXACT H (+) (-B) via Clipper2's Minkowski sum: correct for NON-CONVEX voids (stone
                // fractures) where the convex hull below over-excludes usable material. MinkowskiSum
                // sweeps holePath along -B and unions the quads internally (NonZero), so the result is
                // the true, possibly non-convex, filled forbidden region.
                Clipper2Lib::Path64 negB;
                negB.reserve(bPath.size());
                for (auto& b : bPath) negB.push_back(Clipper2Lib::Point64(-b.x, -b.y));
                Clipper2Lib::Paths64 mink = Clipper2Lib::MinkowskiSum(holePath, negB, true);
                // Keep only the OUTER (positive-area) loops. MinkowskiSum with opposite-winding
                // inputs can emit spurious interior holes (a CW loop punched into the sum); leaving
                // them in would open a gap in the forbidden zone and let a part drop into the void.
                // Filling every hole is conservative-safe (only ever over-excludes) and preserves the
                // non-convex outer boundary that hugs the void's concavities — the actual density win.
                for (auto& loop : mink)
                    if (Clipper2Lib::Area(loop) > 0) forbiddenZone.push_back(std::move(loop));
                if (forbiddenZone.empty()) continue;
            } else {
                // Convex-hull approximation of the pairwise vertex sums {h - b}: exact for convex
                // shapes, conservative (slightly larger) for concave ones. Fast default.
                std::vector<Clipper2Lib::Point64> pairwiseSums;
                pairwiseSums.reserve(holePath.size() * bPath.size());
                for (auto& h : holePath) {
                    for (auto& b : bPath) {
                        pairwiseSums.push_back(Clipper2Lib::Point64(h.x - b.x, h.y - b.y));
                    }
                }

                // Convex hull via Andrew's monotone chain
                auto cross64 = [](const Clipper2Lib::Point64& O,
                                  const Clipper2Lib::Point64& A,
                                  const Clipper2Lib::Point64& B) -> double {
                    return static_cast<double>(A.x - O.x) * static_cast<double>(B.y - O.y)
                         - static_cast<double>(A.y - O.y) * static_cast<double>(B.x - O.x);
                };

                std::sort(pairwiseSums.begin(), pairwiseSums.end(),
                    [](const Clipper2Lib::Point64& a, const Clipper2Lib::Point64& b) {
                        return a.x < b.x || (a.x == b.x && a.y < b.y);
                    });
                pairwiseSums.erase(
                    std::unique(pairwiseSums.begin(), pairwiseSums.end(),
                        [](const Clipper2Lib::Point64& a, const Clipper2Lib::Point64& b) {
                            return a.x == b.x && a.y == b.y;
                        }),
                    pairwiseSums.end());

                int n = static_cast<int>(pairwiseSums.size());
                if (n < 3) continue;

                std::vector<Clipper2Lib::Point64> hull(2 * n);
                int k = 0;
                for (int j = 0; j < n; j++) {
                    while (k >= 2 && cross64(hull[k-2], hull[k-1], pairwiseSums[j]) <= 0) k--;
                    hull[k++] = pairwiseSums[j];
                }
                int lower_size = k + 1;
                for (int j = n - 2; j >= 0; j--) {
                    while (k >= lower_size && cross64(hull[k-2], hull[k-1], pairwiseSums[j]) <= 0) k--;
                    hull[k++] = pairwiseSums[j];
                }
                hull.resize(k - 1);

                forbiddenZone = { Clipper2Lib::Path64(hull.begin(), hull.end()) };
            }

            // Inflate forbidden zone by spacing to compensate for the rendering
            // displacement between adjusted and original polygon reference points
            if (config.spacing > 0 && !forbiddenZone.empty() && !forbiddenZone[0].empty()) {
                double inflateDelta = config.spacing * scale;
                Clipper2Lib::ClipperOffset co;
                co.AddPaths(forbiddenZone, Clipper2Lib::JoinType::Miter, Clipper2Lib::EndType::Polygon);
                Clipper2Lib::Paths64 inflated;
                co.Execute(inflateDelta, inflated);
                if (!inflated.empty()) {
                    forbiddenZone = inflated;
                }
            }

            // Subtract from IFP
            if (!forbiddenZone.empty() && !forbiddenZone[0].empty()) {
                Clipper2Lib::Clipper64 diff;
                diff.AddSubject(ifpPaths);
                diff.AddClip(forbiddenZone);
                Clipper2Lib::Paths64 result;
                diff.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, result);
                ifpPaths = result;
            }
        }

        if (ifpPaths.empty()) {
            return none();
        }

        // Convert back to nest coordinates, shifted by B[0]
        std::vector<std::shared_ptr<NFP>> f;
        for (auto& path : ifpPaths) {
            auto nfp = std::make_shared<NFP>();
            for (auto& pt : path) {
                nfp->AddPoint(Point(
                    static_cast<double>(pt.x) / scale + B[0].x,
                    static_cast<double>(pt.y) / scale + B[0].y));
            }
            if (nfp->length() > 0) {
                f.push_back(nfp);
            }
        }

        if (f.empty()) return none();

        if (A.source.has_value() && B.source.has_value()) {
            DbCacheKey doc;
            doc.A = A.source.value();
            doc.B = B.source.value();
            doc.ARotation = 0;
            doc.BRotation = B.Rotation;
            doc.Type = config.exactFit ? 4 : 1;   // inner-fit entry (see find above — avoids outer-key collision)
            doc.nfp = f;
            window.db->insert(doc, true);
        }
        return f;
    }

    // No holes: IFP is just the children from the frame NFP result
#ifdef NFP_DEBUG
    {
        double mnx=1e18,mny=1e18,mxx=-1e18,mxy=-1e18;
        for (auto& ch : nfpResult->children) for (int q=0;q<ch->length();q++){auto&p=(*ch)[q];
            mnx=std::min(mnx,p.x);mny=std::min(mny,p.y);mxx=std::max(mxx,p.x);mxy=std::max(mxy,p.y);}
        double abx0=1e18,aby0=1e18,abx1=-1e18,aby1=-1e18;
        for(int q=0;q<A.length();q++){mnx=mnx;double x=A[q].x,y=A[q].y;abx0=std::min(abx0,x);aby0=std::min(aby0,y);abx1=std::max(abx1,x);aby1=std::max(aby1,y);}
        double bbx0=1e18,bby0=1e18,bbx1=-1e18,bby1=-1e18;
        for(int q=0;q<B.length();q++){double x=B[q].x,y=B[q].y;bbx0=std::min(bbx0,x);bby0=std::min(bby0,y);bbx1=std::max(bbx1,x);bby1=std::max(bby1,y);}
        fprintf(stderr,"[IFP] B.src=%d rot=%.0f B[0]=(%.1f,%.1f) Bbbox=[%.1f,%.1f]-[%.1f,%.1f] Abbox=[%.1f,%.1f]-[%.1f,%.1f] IFPbbox=[%.1f,%.1f]-[%.1f,%.1f]\n",
            B.source.value_or(-1),B.Rotation,B[0].x,B[0].y,bbx0,bby0,bbx1,bby1,abx0,aby0,abx1,aby1,mnx,mny,mxx,mxy);
    }
#endif
    // Drop forbiddenLobe children — extra outer regions of the frame NFP are not IFP loops.
    std::vector<std::shared_ptr<NFP>> ifpLoops;
    ifpLoops.reserve(nfpResult->children.size());
    for (auto& child : nfpResult->children) {
        if (!child->forbiddenLobe) ifpLoops.push_back(child);
    }
    if (ifpLoops.empty()) return none();

    if (A.source.has_value() && B.source.has_value()) {
        DbCacheKey doc;
        doc.A = A.source.value();
        doc.B = B.source.value();
        doc.ARotation = 0;
        doc.BRotation = B.Rotation;
        doc.Type = config.exactFit ? 4 : 1;   // inner-fit entry (see find above — avoids outer-key collision)
        doc.nfp = ifpLoops;
        window.db->insert(doc, true);
    }
    return ifpLoops;
}


NfpPair NfpWorker::process(NfpPair pair) {
    auto A = rotatePolygon(*pair.A, pair.ARotation);
    auto B = rotatePolygon(*pair.B, pair.BRotation);
    if (SymmetricNfp) {
        A.source = pair.Asource;
        B.source = pair.Bsource;
        if (auto nfp = pairNfp(A, B)) {
            pair.A = nullptr;
            pair.B = nullptr;
            pair.nfp = nfp;
            return pair;
        }
    }

    auto Ac = ClipperUtil::ScaleUpPaths(A, 10000000);
    auto Bc = ClipperUtil::ScaleUpPaths(B, 10000000);
    for (auto& pt : Bc) {
        pt.x *= -1;
        pt.y *= -1;
    }

    // MinkowskiSum(A, -B) (pattern=A, path=-B), matching the C# engine (Background.process). The
    // swapped order (Bc, Ac) is only equivalent for convex parts; for CONCAVE parts it yields a wrong
    // NFP and overlapping placements. This is the pairwise NFP that pmapDeepNest caches for placeParts.
    auto solution = minkowskiNfpLoops(Ac, Bc);
    std::shared_ptr<NFP> clipperNfp;
    std::optional<double> largestArea;
    int primaryIndex = -1;

    // Primary outer = the largest CCW loop (most-negative SVGNest-signed area). A concave
    // NFP is often MULTI-REGION: keep EVERY other loop too — CCW loops are additional
    // forbidden lobes (forbiddenLobe=true), CW loops are holes/pockets where B fits.
    // The old "largest loop only" selection dropped real exclusion zones, letting parts
    // be placed inside a discarded lobe (exactly on top of an identical part).
    for (size_t i = 0; i < solution.size(); i++) {
        NFP n = toNestCoordinates(solution[i], 10000000);
        double sarea = -GeometryUtil::polygonArea(n);
        if (!largestArea.has_value() || *largestArea < sarea) {
            clipperNfp = std::make_shared<NFP>(n);
            largestArea = sarea;
            primaryIndex = static_cast<int>(i);
        }
    }
    if (!clipperNfp) {
        pair.A = nullptr;
        pair.B = nullptr;
        pair.nfp = nullptr;
        return pair;
    }
    for (size_t i = 0; i < solution.size(); i++) {
        if (static_cast<int>(i) == primaryIndex) continue;
        auto child = std::make_shared<NFP>(toNestCoordinates(solution[i], 10000000));
        if (child->length() < 3) continue;
        if (GeometryUtil::polygonArea(*child) < 0) {
            // CCW loop = additional forbidden region (multi-lobe NFP) — always keep.
            child->forbiddenLobe = true;
        } else {
            // CW loop = either a genuine NFP hole (pocket where B fits without overlap)
            // or the deep-overlap interior ARTIFACT of the quad-union sweep. Validate by
            // actually testing overlap; drop artifacts (their area stays covered by the
            // outer loop's fill, so dropping is exactly the old correct convex behavior).
            Clipper2Lib::Point64 ip;
            if (!interiorPointOf(solution[i], ip) || !isGenuineNfpHole(Ac, Bc, ip)) continue;
        }
        clipperNfp->children.push_back(child);
    }

    for (int i = 0; i < clipperNfp->length(); i++) {
        (*clipperNfp)[i].x += B[0].x;
        (*clipperNfp)[i].y += B[0].y;
    }
    for (auto& child : clipperNfp->children) {
        for (int i = 0; i < child->length(); i++) {
            (*child)[i].x += B[0].x;
            (*child)[i].y += B[0].y;
        }
    }

    pair.A = nullptr;
    pair.B = nullptr;
    pair.nfp = clipperNfp;

    if (std::getenv("NFP_DUMP_PAIR") != nullptr && clipperNfp) {
        std::cerr << "[NFP_DUMP_PAIR] (" << pair.Asource << "," << pair.Bsource
                  << "," << pair.ARotation << "," << pair.BRotation << ") "
                  << clipperNfp->length() << " pts, area="
                  << GeometryUtil::polygonArea(*clipperNfp) << ", loops_in_solution="
                  << solution.size() << ":";
        for (int i = 0; i < clipperNfp->length(); i++)
            std::cerr << " " << (*clipperNfp)[i].x << "," << (*clipperNfp)[i].y;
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
    if (db) db->setWindow(this);
}

NfpCache& NfpCache::operator=(NfpCache&& other) noexcept {
    if (this != &other) {
        nfpCache = std::move(other.nfpCache);
        db = std::move(other.db);
        if (db) db->setWindow(this);
    }
    return *this;
}

uint64_t dbCache::getKey(const DbCacheKey& obj) const {
    uint64_t k = 0;
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.A.value_or(-1) + 1)));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.B.value_or(-1) + 1)));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(
        static_cast<int32_t>(std::round(obj.ARotation * 10000)))));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(
        static_cast<int32_t>(std::round(obj.BRotation * 10000)))));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.Type)));
    return k;
}

bool dbCache::has(const DbCacheKey& obj) {
    std::shared_lock<std::shared_mutex> lock(lockobj);
    auto key = getKey(obj);
    return window->nfpCache.count(key) > 0;
}

void dbCache::insert(const DbCacheKey& obj, bool inner) {
    auto key = getKey(obj);
    std::unique_lock<std::shared_mutex> lock(lockobj);
    if (!window->nfpCache.count(key)) {
        window->nfpCache[key] = NfpWorker::cloneNfp(obj.nfp, inner);
    }
}

std::vector<std::shared_ptr<NFP>> dbCache::find(const DbCacheKey& obj, bool inner) {
    std::shared_lock<std::shared_mutex> lock(lockobj);
    auto key = getKey(obj);
    auto it = window->nfpCache.find(key);
    if (it != window->nfpCache.end()) {
        return it->second;  // Return cached shared_ptrs directly — callers clone before modifying
    }
    return {};
}
