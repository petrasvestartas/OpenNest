// The Simplify component's outline code with the parts of SvgNest, clipper_util and Simplify it called.
// NFP, SvgPoint and Config are cut down to the members used here.
using System;
using System.Collections.Generic;
using System.Linq;
using ClipperLib;
using Rhino.Geometry;

namespace nest_lib
{
    public class SvgPoint { public double x, y; public bool marked; public SvgPoint(double x, double y) { this.x = x; this.y = y; } }
    public class NFP
    {
        public SvgPoint[] Points = new SvgPoint[0];
        public void AddPoint(SvgPoint p) { Points = Points.Append(p).ToArray(); }
        public void push(SvgPoint p) { AddPoint(p); }
        public SvgPoint this[int i] { get { return Points[i]; } }
        public int length { get { return Points.Length; } }
    }
    static class GeometryUtil
    { public static bool _almostEqual(double a, double b) { return Math.Abs(a - b) < (float)Math.Pow(10, -9); } }
    static class clipper_util
    {
        public static ClipperLib.IntPoint[] ScaleUpPaths(NFP p, double scale = 1)
        {
            List<ClipperLib.IntPoint> ret = new List<ClipperLib.IntPoint>();

            for (int i = 0; i < p.Points.Count(); i++)
            {
                //p.Points[i] = new SvgNestPort.SvgPoint((float)Math.Round(p.Points[i].x * scale), (float)Math.Round(p.Points[i].y * scale));
                ret.Add(new ClipperLib.IntPoint(
                    (long)Math.Round((decimal)p.Points[i].x * (decimal)scale),
                    (long)Math.Round((decimal)p.Points[i].y * (decimal)scale)
                ));

            }
            return ret.ToArray();
        }
    }
    public class Simplify
    {

        // to suit your point format, run search/replace for '.x' and '.y';
        // for 3D version, see 3d branch (configurability would draw significant performance overhead)

        // square distance between 2 points
        public static double getSqDist(SvgPoint p1, SvgPoint p2)
        {

            var dx = p1.x - p2.x;
            var dy = p1.y - p2.y;

            return dx * dx + dy * dy;
        }

        // square distance from a point to a segment
        public static double getSqSegDist(SvgPoint p, SvgPoint p1, SvgPoint p2)
        {

            var x = p1.x;
            var y = p1.y;
            var dx = p2.x - x;
            var dy = p2.y - y;

            if (dx != 0 || dy != 0)
            {

                var t = ((p.x - x) * dx + (p.y - y) * dy) / (dx * dx + dy * dy);

                if (t > 1)
                {
                    x = p2.x;
                    y = p2.y;

                }
                else if (t > 0)
                {
                    x += dx * t;
                    y += dy * t;
                }
            }

            dx = p.x - x;
            dy = p.y - y;

            return dx * dx + dy * dy;
        }
        // rest of the code doesn't care about point format

        // basic distance-based simplification
        public static NFP simplifyRadialDist(NFP points, double? sqTolerance)
        {

            var prevPoint = points[0];
            var newPoints = new NFP();
            newPoints.AddPoint(prevPoint);

            SvgPoint point = null;
            int i = 1;
            for (var len = points.length; i < len; i++)
            {
                point = points[i];

                if (point.marked || getSqDist(point, prevPoint) > sqTolerance)
                {
                    newPoints.AddPoint(point);
                    prevPoint = point;
                }
            }

            if (prevPoint != point) newPoints.AddPoint(point);
            return newPoints;
        }


        public static void simplifyDPStep(NFP points, int first, int last, double? sqTolerance, NFP simplified)
        {
            var maxSqDist = sqTolerance;
            var index = -1;
            var marked = false;
            for (var i = first + 1; i < last; i++)
            {
                var sqDist = getSqSegDist(points[i], points[first], points[last]);

                if (sqDist > maxSqDist)
                {
                    index = i;
                    maxSqDist = sqDist;
                }
                /*if(points[i].marked && maxSqDist <= sqTolerance){
                    index = i;
                    marked = true;
                }*/
            }

            /*if(!points[index] && maxSqDist > sqTolerance){
                console.log('shit shit shit');
            }*/

            if (maxSqDist > sqTolerance || marked)
            {
                if (index - first > 1) simplifyDPStep(points, first, index, sqTolerance, simplified);
                simplified.push(points[index]);
                if (last - index > 1) simplifyDPStep(points, index, last, sqTolerance, simplified);
            }
        }

        // simplification using Ramer-Douglas-Peucker algorithm
        public static NFP simplifyDouglasPeucker(NFP points, double? sqTolerance)
        {
            var last = points.length - 1;

            var simplified = new NFP();
            simplified.AddPoint(points[0]);
            simplifyDPStep(points, 0, last, sqTolerance, simplified);
            simplified.push(points[last]);

            return simplified;
        }

        // both algorithms combined for awesome performance
        public static NFP simplify(NFP points, double? tolerance, bool highestQuality)
        {

            if (points.length <= 2) return points;

            var sqTolerance = (tolerance != null) ? (tolerance * tolerance) : 1;

            points = highestQuality ? points : simplifyRadialDist(points, sqTolerance);
            points = simplifyDouglasPeucker(points, sqTolerance);

            return points;
        }
    }

    public static class SvgNest
    {
        public static class Config { public static double curveTolerance = 0.72, clipperScale = 10000000; }
        public static ClipperLib.IntPoint[] svgToClipper(NFP polygon)
        {



            var d = clipper_util.ScaleUpPaths(polygon, Config.clipperScale);
            return d.ToArray();

            return polygon.Points.Select(z => new IntPoint((long)z.x, (long)z.y)).ToArray();
        }

        public static NFP cleanPolygon2(NFP polygon)
        {
            var p = svgToClipper(polygon);
            // remove self-intersections and find the biggest polygon that's left
            var simple = ClipperLib.Clipper.SimplifyPolygon(p.ToList(), ClipperLib.PolyFillType.pftNonZero);

            if (simple == null || simple.Count == 0)
            {
                return null;
            }

            var biggest = simple[0];
            var biggestarea = Math.Abs(ClipperLib.Clipper.Area(biggest));
            for (var i = 1; i < simple.Count; i++)
            {
                var area = Math.Abs(ClipperLib.Clipper.Area(simple[i]));
                if (area > biggestarea)
                {
                    biggest = simple[i];
                    biggestarea = area;
                }
            }

            // clean up singularities, coincident points and edges
            var clean = ClipperLib.Clipper.CleanPolygon(biggest, 0.01 *
                Config.curveTolerance * Config.clipperScale);

            if (clean == null || clean.Count == 0)
            {
                return null;
            }
            var cleaned = clipperToSvg(clean);

            // remove duplicate endpoints
            var start = cleaned[0];
            var end = cleaned[cleaned.length - 1];
            if (start == end || (GeometryUtil._almostEqual(start.x, end.x)
                && GeometryUtil._almostEqual(start.y, end.y)))
            {
                cleaned.Points = cleaned.Points.Take(cleaned.Points.Count() - 1).ToArray();
            }

            return cleaned;

        }

        public static NFP clipperToSvg(IList<IntPoint> polygon)
        {
            List<SvgPoint> ret = new List<SvgPoint>();

            for (var i = 0; i < polygon.Count; i++)
            {
                ret.Add(new SvgPoint(polygon[i].X / Config.clipperScale, polygon[i].Y / Config.clipperScale));
            }

            return new NFP() { Points = ret.ToArray() };
        }
    }

    public static class SimplifyOutline
    {
        public static Polyline Run(double[] xy, double amount, out double offsetUsed)
        {
            SvgNest.Config.curveTolerance = amount > 0 ? amount : 0.1;
            offsetUsed = 0.0;
            var orig = new NFP();
            for (int i = 0; i < xy.Length; i += 2) orig.AddPoint(new SvgPoint(xy[i], xy[i + 1]));
            // 2) Clipper cleanup of the input (remove self-intersections, keep the biggest loop)
            var cleaned = SvgNest.cleanPolygon2(orig);
            NFP work = (cleaned != null && cleaned.length > 2) ? cleaned : orig;

            double scale = SvgNest.Config.clipperScale;
            double eps = 1e-9;   // float on-edge tolerance for containment tests
            if (amount <= 0) return ToClosedPolyline(work);   // "clean only", no reduction

            // 3) Douglas-Peucker on the ORIGINAL -> drops vertices. DP keeps every original point within
            //    `amount` of the simplified curve, so the original sits at most `amount` outside it.
            NFP simple = Simplify.simplify(work, amount, true);
            if (simple == null || simple.length < 3) simple = work;
            var cleanedS = SvgNest.cleanPolygon2(simple);
            if (cleanedS != null && cleanedS.length > 2) simple = cleanedS;

            // 4) AUTO OFFSET = max distance any ORIGINAL vertex sits OUTSIDE the simplified outline, measured
            //    in FLOAT space (no integer quantization, which could under-measure and leave a vertex out).
            //    Offset the simplified OUTWARD by that + a margin so every original point falls back inside.
            //    jtRound is a guaranteed superset of the simplified outline; the margin absorbs the
            //    round-facet deviation + the integer-rounding error in the Clipper offset.
            double maxOut = 0.0;
            foreach (var v in orig.Points)
            {
                if (!PointInPolyF(v.x, v.y, simple, eps))   // strictly outside the simplified outline
                {
                    double d = DistPointToPolygon(v, simple);
                    if (d > maxOut) maxOut = d;
                }
            }

            NFP result = simple;
            if (maxOut > 1e-12)
            {
                double off = maxOut * 1.15 + 16.0 / Math.Max(1.0, scale);   // margin: round-facet + quantization
                NFP inflated = OffsetOutward(simple, off, scale, JoinType.jtRound);
                if (inflated != null && inflated.length >= 3) { result = inflated; offsetUsed = off; }
            }

            // 5) VERIFY containment: every ORIGINAL vertex must be inside/on the result. If any escaped (rounding
            //    / a thin notch), fall back to a GUARANTEED dilation of the original by `amount` (round joins =>
            //    true superset), trimmed by DP at amount/2 (which can cut back at most amount/2, so it stays
            //    >= amount/2 outside the original => still contains it).
            if (!ContainsAll(orig, result, eps))
            {
                NFP dil = OffsetOutward(work, amount, scale, JoinType.jtRound);
                if (dil != null && dil.length >= 3)
                {
                    NFP dilSimple = Simplify.simplify(dil, 0.5 * amount, true);
                    var dc = SvgNest.cleanPolygon2(dilSimple);
                    if (dc != null && dc.length > 2) dilSimple = dc;
                    result = (dilSimple != null && dilSimple.length >= 3 && ContainsAll(orig, dilSimple, eps)) ? dilSimple : dil;
                    offsetUsed = amount;
                }
            }

            return ToClosedPolyline(result);
        }

        // Min distance (model units) from point p to the closed polygon's edges.
        private static double DistPointToPolygon(SvgPoint p, NFP poly)
        {
            double best = double.MaxValue;
            int m = poly.length;
            if (m < 2) return 0.0;
            for (int i = 0; i < m; i++)
            {
                var a = poly[i];
                var b = poly[(i + 1) % m];
                double d = DistPointToSeg(p.x, p.y, a.x, a.y, b.x, b.y);
                if (d < best) best = d;
            }
            return best == double.MaxValue ? 0.0 : best;
        }

        private static double DistPointToSeg(double px, double py, double ax, double ay, double bx, double by)
        {
            double dx = bx - ax, dy = by - ay;
            double len2 = dx * dx + dy * dy;
            double t = len2 > 1e-18 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0;
            if (t < 0) t = 0; else if (t > 1) t = 1;
            double cx = ax + t * dx, cy = ay + t * dy;
            double ex = px - cx, ey = py - cy;
            return Math.Sqrt(ex * ex + ey * ey);
        }

        // True if every original vertex is inside/on `poly` — FLOAT space (no integer quantization).
        private static bool ContainsAll(NFP orig, NFP poly, double eps)
        {
            if (poly == null || poly.length < 3) return false;
            foreach (var v in orig.Points)
                if (!PointInPolyF(v.x, v.y, poly, eps)) return false;
            return true;
        }

        // Float-space point-in-polygon (even-odd ray cast). A point within `eps` of an edge counts as inside
        // (on-boundary == contained). Orientation-independent, so winding doesn't matter.
        private static bool PointInPolyF(double px, double py, NFP poly, double eps)
        {
            int m = poly.length;
            if (m < 3) return false;
            bool inside = false;
            for (int i = 0, j = m - 1; i < m; j = i++)
            {
                double xi = poly[i].x, yi = poly[i].y;
                double xj = poly[j].x, yj = poly[j].y;
                if (DistPointToSeg(px, py, xi, yi, xj, yj) <= eps) return true;   // on/near boundary
                bool crosses = ((yi > py) != (yj > py)) &&
                               (px < (xj - xi) * (py - yi) / (yj - yi) + xi);
                if (crosses) inside = !inside;
            }
            return inside;
        }

        // Offset a polygon OUTWARD by `delta` model units; returns the largest resulting loop (superset of input).
        private static NFP OffsetOutward(NFP poly, double delta, double scale, JoinType join)
        {
            var path = SvgNest.svgToClipper(poly).ToList();
            if (path.Count < 3) return null;
            if (!Clipper.Orientation(path)) path.Reverse();   // ensure CCW so +delta expands (not shrinks)
            var co = new ClipperOffset(2.0, Math.Max(1.0, 0.1 * delta * scale));
            co.AddPath(path, join, EndType.etClosedPolygon);
            var sol = new List<List<IntPoint>>();
            co.Execute(ref sol, delta * scale);               // positive delta = expand
            if (sol == null || sol.Count == 0) return null;
            var big = sol[0]; double ba = Math.Abs(Clipper.Area(big));
            for (int i = 1; i < sol.Count; i++)
            {
                double a = Math.Abs(Clipper.Area(sol[i]));
                if (a > ba) { ba = a; big = sol[i]; }
            }
            return PathToNfp(big, scale);
        }

        private static Polyline ToClosedPolyline(NFP nfp)
        {
            var outPl = new Polyline();
            if (nfp == null) return outPl;
            for (int i = 0; i < nfp.length; i++) outPl.Add(new Point3d(nfp[i].x, nfp[i].y, 0));
            if (outPl.Count > 0) outPl.Add(outPl[0]);   // close
            return outPl;
        }

        private static NFP PathToNfp(List<IntPoint> path, double scale)
        {
            var nfp = new NFP();
            foreach (var ip in path) nfp.AddPoint(new SvgPoint(ip.X / scale, ip.Y / scale));
            return nfp;
        }
        }
}
