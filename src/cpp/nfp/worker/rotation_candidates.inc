// Part of NfpWorker.cpp (included there, inside namespace nest): which angles a part is tried at,
// and at which it looks the same.

// =============================================================================
// Smart rotations — per-part own orientations + candidate ordering
// =============================================================================

namespace {
inline double circularDistDeg(double a, double b) {
    double d = std::fmod(std::fabs(a - b), 360.0);

    if (d > 180.0)
        return 360.0 - d;

    return d;
}

/// Append `a` unless an angle within 0.5 deg is already present.
inline void addAngleDedup(std::vector<float>& list, float a) {
    for (float b : list)
        if (circularDistDeg(a, b) < 0.5)
            return;

    list.push_back(a);
}
}

float NfpWorker::normalizeOwnAngle(double degrees) {
    // Snap to the 1/1024-degree lattice (exactly representable in float below 360, so sums and
    // differences of engine angles are exact and rotation-keyed caches see identical bits).
    double a = std::fmod(degrees, 360.0);

    if (a < 0)
        a += 360.0;

    a = std::round(a * 1024.0) / 1024.0;

    if (a >= 360.0)
        a -= 360.0;

    return static_cast<float>(a);
}

bool NfpWorker::latticeAngle(float degrees) {
    if (!(degrees >= 0.0f) || degrees >= 360.0f)
        return false;

    const float k = degrees * 1024.0f; // exact (power-of-two scale)

    return k == std::floor(k);
}

std::vector<float> NfpWorker::computeOwnAngles(const NFP& polygon) {
    std::vector<float> out;
    const int n = polygon.length();

    if (n < 3)
        return out;

    // theta_mrr: rotating calipers. The min-area enclosing rectangle has a side collinear with a
    // hull edge; for every hull edge (direction phi) rotate the hull by -phi and measure its
    // axis-aligned bbox. Rotating the PART by -phi then aligns that rectangle with the sheet.
    double thetaMrr = 0;
    bool haveMrr = false;
    auto hull = getHull(polygon);
    int hn;

    if (hull)
        hn = hull->length();
    else
        hn = 0;

    if (hn >= 3) {
        double bestArea = std::numeric_limits<double>::infinity();

        for (int e = 0; e < hn; e++) {
            const Point& p0 = (*hull)[e];
            const Point& p1 = (*hull)[(e + 1) % hn];
            const double dx = p1.x - p0.x;
            const double dy = p1.y - p0.y;

            if (dx * dx + dy * dy < 1e-18)
                continue;

            const double phi = std::atan2(dy, dx);
            const double c = std::cos(-phi);
            const double s = std::sin(-phi);
            double mnx = std::numeric_limits<double>::infinity();
            double mny = mnx;
            double mxx = -mnx;
            double mxy = -mnx;

            for (int k = 0; k < hn; k++) {
                const double x = (*hull)[k].x * c - (*hull)[k].y * s;
                const double y = (*hull)[k].x * s + (*hull)[k].y * c;
                mnx = std::min(mnx, x);
                mxx = std::max(mxx, x);
                mny = std::min(mny, y);
                mxy = std::max(mxy, y);
            }

            const double area = (mxx - mnx) * (mxy - mny);

            if (area < bestArea * (1.0 - 1e-9)) {
                bestArea = area;
                thetaMrr = -phi * 180.0 / PI;
                haveMrr = true;
            }
        }
    }

    // theta_le: make the longest OUTLINE edge horizontal.
    double thetaLe = 0;
    double bestLen2 = -1;

    for (int e = 0; e < n; e++) {
        const Point& p0 = polygon[e];
        const Point& p1 = polygon[(e + 1) % n];
        const double dx = p1.x - p0.x;
        const double dy = p1.y - p0.y;
        const double l2 = dx * dx + dy * dy;

        if (l2 > bestLen2) {
            bestLen2 = l2;
            thetaLe = -std::atan2(dy, dx) * 180.0 / PI;
        }
    }

    if (haveMrr)
        for (int j = 0; j < 4; j++)
            addAngleDedup(out, normalizeOwnAngle(thetaMrr + 90.0 * j));

    if (bestLen2 > 0)
        for (int j = 0; j < 4; j++)
            addAngleDedup(out, normalizeOwnAngle(thetaLe + 90.0 * j));

    return out;
}

std::vector<float> NfpWorker::smartCandidateAngles(
    float geneAngle, const std::vector<float>& own, const NestConfig& config
) {
    std::vector<float> list;
    list.push_back(geneAngle);

    for (float a : own)
        addAngleDedup(list, a);

    if (config.rotationTiltDeg > 0) {
        for (float a : own) {
            addAngleDedup(list, normalizeOwnAngle(static_cast<double>(a) - config.rotationTiltDeg));
            addAngleDedup(list, normalizeOwnAngle(static_cast<double>(a) + config.rotationTiltDeg));
        }
    }

    const int nSensible = static_cast<int>(list.size()); // gene + own + tilts (never trimmed)

    // Grid fill-ins, nearest the gene first. Same float expression as the GA's genes
    // (k * (360/N)) so grid angles hit the same cache keys the GA population uses.
    int N;

    if (config.rotations > 0)
        N = config.rotations;
    else
        N = 1;

    const float step = 360.0f / N;
    std::vector<std::pair<double, int>> grid;
    grid.reserve(N);

    for (int k = 0; k < N; k++)
        grid.push_back({circularDistDeg(static_cast<float>(k) * step, geneAngle), k});

    std::stable_sort(
        grid.begin(), grid.end(),
        [](const std::pair<double, int>& a, const std::pair<double, int>& b) {
            return a.first < b.first;
        }
    );

    int cap = std::max(8, (nSensible - 1) + 4); // max(8, |S|+4)
    cap = std::min(cap, std::max(config.rotationCandidateCap, nSensible));

    for (auto& g : grid) {
        if (static_cast<int>(list.size()) >= cap)
            break;

        addAngleDedup(list, static_cast<float>(g.second) * step);
    }

    return list;
}

// =============================================================================
// Fit-angle rescue — rotations at which a part's bounding box fits the sheet's
// =============================================================================

namespace {

/// How far the bounding box of a turned outline is larger than that of a sheet.
struct BoxSlack {
    const NFP& outline;
    double width;
    double height;
    double tolerance;

    /// max(bboxW - W, bboxH - H) of the outline rotated by `deg` degrees (same convention as
    /// rotatePolygon). Below 0 the bbox fits strictly inside the sheet's.
    double at(double deg) const {
        const double a = deg * PI / 180.0;
        const double c = std::cos(a);
        const double s = std::sin(a);
        double mnx = std::numeric_limits<double>::infinity();
        double mny = mnx;
        double mxx = -mnx;
        double mxy = -mnx;

        for (int k = 0; k < outline.length(); k++) {
            const double x = outline[k].x * c - outline[k].y * s;
            const double y = outline[k].x * s + outline[k].y * c;
            mnx = std::min(mnx, x);
            mxx = std::max(mxx, x);
            mny = std::min(mny, y);
            mxy = std::max(mxy, y);
        }

        return std::max((mxx - mnx) - width, (mxy - mny) - height);
    }

    bool fits(double deg) const {
        return at(deg) < -tolerance;
    }

    /// Golden-section minimum between `lo` and `hi`: the slack is piecewise smooth, locally
    /// unimodal at this scale.
    double lowest(double lo, double hi) const {
        const double g = 0.5 * (std::sqrt(5.0) - 1.0);
        double x1 = hi - g * (hi - lo);
        double x2 = lo + g * (hi - lo);
        double f1 = at(x1);
        double f2 = at(x2);

        for (int it = 0; it < 80; it++) {
            if (f1 < f2) {
                hi = x2;
                x2 = x1;
                f2 = f1;
                x1 = hi - g * (hi - lo);
                f1 = at(x1);
            } else {
                lo = x1;
                x1 = x2;
                f1 = f2;
                x2 = lo + g * (hi - lo);
                f2 = at(x2);
            }
        }

        return 0.5 * (lo + hi);
    }

    /// The boundary between an angle that does not fit and one that does, by bisection.
    double boundary(double bad, double good) const {
        for (int it = 0; it < 40; it++) {
            const double mid = 0.5 * (bad + good);
            (fits(mid) ? good : bad) = mid;
        }

        return good;
    }
};

struct AngleRange {
    double lo;
    double hi;
};

/// The ranges of angles that fit, widest first. `ok` has one sample per `step` degrees, and at
/// least one does not fit.
std::vector<AngleRange> fittingRanges(
    const BoxSlack& slack, const std::vector<char>& ok, double step
) {
    const int count = static_cast<int>(ok.size());
    // from a sample that does not fit, so that every range is closed
    int first = 0;

    while (ok[first])
        first++;

    std::vector<AngleRange> ranges;
    double lo = 0;

    for (int t = 1; t <= count; t++) {
        const int prev = (first + t - 1) % count;
        const int cur = (first + t) % count;
        const double aPrev = (first + t - 1) * step;
        const double aCur = (first + t) * step; // unwrapped

        if (ok[cur] && !ok[prev])
            lo = slack.boundary(aPrev, aCur);
        else if (!ok[cur] && ok[prev])
            ranges.push_back({lo, slack.boundary(aCur, aPrev)});
    }

    std::stable_sort(ranges.begin(), ranges.end(), [](const AngleRange& a, const AngleRange& b) {
        return (a.hi - a.lo) > (b.hi - b.lo);
    });

    return ranges;
}

} // namespace

std::vector<float> NfpWorker::computeFitAngles(const NFP& part, const NFP& sheet, int maxAngles) {
    std::vector<float> out;

    if (part.length() < 3 || sheet.length() < 3 || maxAngles <= 0)
        return out;

    const auto sb = GeometryUtil::getPolygonBounds(sheet);

    if (!(sb.width > 0 && sb.height > 0))
        return out;

    // The axis-aligned bbox of a rotated part equals that of its rotated convex hull.
    auto hull = getHull(part);
    const BoxSlack slack{(hull && hull->length() >= 3) ? *hull : part,
        sb.width,
        sb.height,
        1e-9 * std::max(sb.width, sb.height)};

    // Coarse scan of [0,360) at 0.25 deg.
    const int N = 1440;
    const double step = 360.0 / N;
    std::vector<char> ok(N);
    int nOk = 0;
    int kBest = 0;
    double least = std::numeric_limits<double>::infinity();

    for (int k = 0; k < N; k++) {
        const double s = slack.at(k * step);
        ok[k] = s < -slack.tolerance;
        nOk += ok[k];

        if (s < least) {
            least = s;
            kBest = k;
        }
    }

    if (nOk == N)
        return out; // fits at every angle: the bbox cannot explain a failure

    if (nOk == 0) { // perhaps a window narrower than the scan step, around the best sample
        const double angle = slack.lowest((kBest - 1) * step, (kBest + 1) * step);

        if (slack.fits(angle))
            out.push_back(normalizeOwnAngle(angle));

        return out;
    }

    for (const AngleRange& r : fittingRanges(slack, ok, step)) {
        if (static_cast<int>(out.size()) >= maxAngles)
            break;

        addAngleDedup(out, normalizeOwnAngle(0.5 * (r.lo + r.hi)));
    }

    return out;
}

std::vector<float> NfpWorker::computeFitSteps(
    const NFP& part,
    int steps,
    const std::vector<float>& tried,
    const NFP& sheet,
    const std::vector<std::pair<double, double>>& sheets,
    int maxAngles
) {
    std::vector<float> out;

    if (part.length() < 3 || sheet.length() < 3 || steps < 1 || maxAngles < 1)
        return out;

    auto hull = getHull(part);
    const NFP& hp = (hull && hull->length() >= 3) ? *hull : part;
    auto fits = [&](double degrees, double W, double H) {
        const double a = degrees * PI / 180.0;
        const double c = std::cos(a);
        const double s = std::sin(a);
        double mnx = std::numeric_limits<double>::infinity();
        double mny = mnx;
        double mxx = -mnx;
        double mxy = -mnx;

        for (int k = 0; k < hp.length(); k++) {
            const double x = hp[k].x * c - hp[k].y * s;
            const double y = hp[k].x * s + hp[k].y * c;
            mnx = std::min(mnx, x);
            mxx = std::max(mxx, x);
            mny = std::min(mny, y);
            mxy = std::max(mxy, y);
        }

        const double tol = 1e-6 * std::max(W, H);

        return mxx - mnx <= W + tol && mxy - mny <= H + tol;
    };

    for (float angle : tried)
        for (const auto& size : sheets)
            if (fits(angle, size.first, size.second))
                return out;

    const auto sb = GeometryUtil::getPolygonBounds(sheet);
    std::vector<int> fitting;

    for (int k = 0; k < steps; k++)
        if (fits(k * 360.0 / steps, sb.width, sb.height))
            fitting.push_back(k);

    const int n = static_cast<int>(fitting.size());
    const int count = std::min(n, maxAngles);

    for (int m = 0; m < count; m++) // the middle one of each of `count` equal ranges
        out.push_back(
            static_cast<float>(fitting[(2 * m + 1) * static_cast<long long>(n) / (2 * count)]) *
            (360.0f / steps)
        );

    return out;
}

// =============================================================================
// Rotational symmetry of a part (NestConfig::skipEquivalentRotations)
// =============================================================================

namespace {
/// Ring `b` is ring `a` started at another vertex, every vertex within `tol`.
bool sameRingShifted(const std::vector<Point>& a, const std::vector<Point>& b, double tol) {
    const size_t n = a.size();

    if (n != b.size() || n == 0)
        return false;

    for (size_t shift = 0; shift < n; shift++) {
        size_t i = 0;

        while (i < n && std::fabs(a[i].x - b[(i + shift) % n].x) <= tol &&
               std::fabs(a[i].y - b[(i + shift) % n].y) <= tol)
            i++;

        if (i == n)
            return true;
    }

    return false;
}

/// The ring turned about a point.
std::vector<Point> turnedAbout(
    const std::vector<Point>& ring, const Point& centre, double radians
) {
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    std::vector<Point> out;
    out.reserve(ring.size());

    for (const Point& p : ring) {
        const double x = p.x - centre.x;
        const double y = p.y - centre.y;
        out.push_back(Point(centre.x + x * c - y * s, centre.y + x * s + y * c));
    }

    return out;
}

/// Angles a and b (degrees) differ by a multiple of 360/k.
bool equivalentAngles(float a, float b, int k) {
    const double period = 360.0 / k;
    double d = std::fmod(std::fabs(static_cast<double>(a) - b), period);

    return d < 1e-3 || period - d < 1e-3;
}
}

int NfpWorker::rotationalSymmetry(const NFP& part, double tolerance) {
    const int n = part.length();

    if (n < 3)
        return 1;

    Point centre(0, 0);

    for (const Point& p : part.Points) {
        centre.x += p.x;
        centre.y += p.y;
    }

    centre.x /= n;
    centre.y /= n;

    // A turn of 360/k permutes the vertices, so k divides their number. Largest k first.
    for (int k = n; k >= 2; k--) {
        if (n % k != 0)
            continue;

        const double angle = 2.0 * PI / k;

        if (!sameRingShifted(turnedAbout(part.Points, centre, angle), part.Points, tolerance))
            continue;

        bool holesMatch = true;

        for (auto& hole : part.children) {
            const auto turned = turnedAbout(hole->Points, centre, angle);
            bool found = false;

            for (auto& other : part.children)
                if (sameRingShifted(turned, other->Points, tolerance)) {
                    found = true;
                    break;
                }

            if (!found) {
                holesMatch = false;
                break;
            }
        }

        if (holesMatch)
            return k;
    }

    return 1;
}
