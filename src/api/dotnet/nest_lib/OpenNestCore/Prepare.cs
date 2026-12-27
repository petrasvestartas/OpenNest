using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Parts for nesting out of whatever is in the model: solids, meshes, surfaces, blocks and
    // drawings. The one place behind the component Prepare and the command OpenNestPrepare. Plates
    // are read by FlatPlates, bent parts by UnrollRhino.
    public sealed partial class Prepare
    {
        public sealed class Item
        {
            public GeometryBase Geometry;
            public string Name; // how the user knows it; parts with different names are no copies
            public string Shown; // its name or number in messages
            public string Side; // user text SIDE_KEY of the object, or null
            public Point3d On = Point3d.Unset; // the side that is to lie up, before the user text
            public Vector3d Up = Vector3d.Unset;
        }

        public sealed class Options
        {
            public double Tolerance = 0.01; // of the document

            // ends of lines closer than this are joined, 0 = by the size of the drawing
            public double Gap;
            public bool FaceOutline; // see FlatPlates.Run

            // paper frames, pointer lines and centre marks are parts and engravings too
            public bool KeepNotes;
            public string Unit = "";
        }

        public FlatPlates Plates { get; private set; }

        // per solid of Plates: its item, for a drawing the outline
        public int[] Source { get; private set; }

        // per solid of Plates: laid flat by Unroll, no way back into the model
        public bool[] Bent { get; private set; }
        public List<KeyValuePair<int, string>> LeftOut { get; } =
            new List<KeyValuePair<int, string>>(); // item and reason
        public List<KeyValuePair<Point3d, string>> Marks { get; } =
            new List<KeyValuePair<Point3d, string>>(); // places to look at
        public List<string> Warnings { get; } = new List<string>();
        public List<string> Remarks { get; } = new List<string>();

        // user text of an object: the side that lies up, see SideText
        public const string SIDE_KEY = "opennest_base";

        // user text of a closed curve that is a hole of the part around it
        public const string HOLE_KEY = "opennest_hole";
        private const string FOLDED = "folded or hollow, not flat";
        private const string OTHER = "no solid, surface, mesh or curve";

        private readonly List<int> _source = new List<int>();
        private readonly Dictionary<string, int> _kinds = new Dictionary<string, int>();
        private double _dashes; // the gap that closes dashed outlines
        private readonly List<bool> _bent = new List<bool>();
        private bool[] _drawn; // drawings are always seen from above: no side to show

        public static Prepare Run(IList<Item> items, Options options)
        {
            Prepare result = new Prepare();
            double tolerance = options.Tolerance;
            List<FlatPlates.Body> bodies = new List<FlatPlates.Body>();
            List<int> curves = new List<int>();

            for (int i = 0; i < items.Count; i++)
            {
                Item item = items[i];

                if (item.Geometry is Curve)
                {
                    curves.Add(i);
                    continue;
                }

                if (
                    !(
                        item.Geometry is Brep
                        || item.Geometry is Extrusion
                        || item.Geometry is Surface
                        || item.Geometry is SubD
                        || item.Geometry is Mesh
                    )
                )
                {
                    result.LeftOut.Add(new KeyValuePair<int, string>(i, OTHER));
                    continue;
                }

                FlatPlates.Body body = new FlatPlates.Body
                {
                    Geometry = item.Geometry,
                    On = item.On,
                    Up = item.Up,
                    Kind = result.Kind(item.Name),
                };

                if (
                    !body.On.IsValid
                    && !body.Up.IsValid
                    && item.Side != null
                    && ReadSide(item.Geometry, item.Side, tolerance, out body.On, out body.Up)
                        is string problem
                )
                    result.Warnings.Add(item.Shown + ": " + problem);

                Surface(body, tolerance);
                result.Add(bodies, body, i, false);
            }

            result.AddDrawings(items, curves, bodies, options);

            // What is bent shows only after the first reading; then its flat parts take its place.
            result.Plates = FlatPlates.Run(bodies, tolerance, 0, options.FaceOutline);
            List<FlatPlates.Body> given = bodies.ToList();
            int[] source = result._source.ToArray();
            bodies.Clear();
            result._source.Clear();
            result._bent.Clear();
            bool changed = false;
            int[] part = new int[given.Count];

            for (int k = 0; k < result.Plates.Parts.Count; k++)
                foreach (int b in result.Plates.Parts[k].Solids)
                    part[b] = k;

            Dictionary<string, bool> tested = new Dictionary<string, bool>();

            for (int b = 0; b < given.Count; b++)
            {
                string why = result.Plates.Problems[b];

                if (
                    why == null
                    && !options.FaceOutline
                    && !given[b].Up.IsValid
                    && !given[b].On.IsValid
                    && Folded(result.Plates, b, part[b], given[b].Geometry, tested)
                )
                    why = FOLDED;

                if (why == null)
                {
                    result.Add(bodies, given[b], source[b], false);
                    continue;
                }

                changed = true;
                List<FlatPlates.Body> flat;

                if (given[b].Geometry == null)
                    flat = null;
                else
                    flat = Unrolled(given[b], tolerance, options.Unit, ref why);

                if (flat == null)
                    result.LeftOut.Add(new KeyValuePair<int, string>(source[b], why));
                else
                    foreach (FlatPlates.Body f in flat)
                        result.Add(bodies, f, source[b], true);
            }

            if (changed)
                result.Plates = FlatPlates.Run(bodies, tolerance, 0, options.FaceOutline);

            result.Source = result._source.ToArray();
            result.Bent = result._bent.ToArray();
            result._drawn = bodies.Select(b => b.Drawing).ToArray();
            result.Tell(items, options);

            return result;
        }

        // Sides chosen beside the objects: faces, points or planes. As many as objects: one after
        // the other, null = no choice. Otherwise each goes to the object it lies on.
        public static List<string> Choose(IList<Item> items, IList<object> sides, double tolerance)
        {
            List<string> problems = new List<string>();

            for (int k = 0; k < sides.Count; k++)
            {
                Point3d on = Point3d.Unset;
                Vector3d up = Vector3d.Unset;

                switch (sides[k])
                {
                    case null:
                        continue;
                    case Point3d p:
                        on = p;
                        break;
                    case Rhino.Geometry.Point p:
                        on = p.Location;
                        break;
                    case Plane p:
                        on = p.Origin;
                        up = p.ZAxis;
                        break;
                    case GeometryBase g
                        when Sides(g, 0, Point3d.Unset, out _, out _, out Point3d at, out _):
                        on = at;
                        break;
                    default:
                        problems.Add(
                            "Side Up " + k + " is no point, plane or flat face and is not used."
                        );
                        continue;
                }

                double Away(Item i) =>
                    i.Geometry is Mesh m ? m.ClosestPoint(on).DistanceTo(on)
                    : FlatPlates.AsBrep(i.Geometry) is Brep b ? b.ClosestPoint(on).DistanceTo(on)
                    : double.MaxValue;
                Item item;

                if (sides.Count == items.Count)
                    item = items[k];
                else
                    item = items.OrderBy(Away).FirstOrDefault();

                double near =
                    item?.Geometry == null
                        ? 0
                        : Math.Max(
                            10 * tolerance,
                            0.02 * item.Geometry.GetBoundingBox(false).Diagonal.Length
                        );

                if (item?.Geometry == null || Away(item) > near)
                {
                    problems.Add("Side Up " + k + " lies on no object and is not used.");
                    continue;
                }

                item.On = on;
                item.Up = up;
                item.Side = null;
            }

            return problems;
        }

        // Every name is a kind of its own, 0 = without a name.
        private int Kind(string name)
        {
            if (string.IsNullOrWhiteSpace(name))
                return 0;

            if (!_kinds.TryGetValue(name, out int kind))
                _kinds.Add(name, kind = _kinds.Count + 1);

            return kind;
        }

        private void Add(List<FlatPlates.Body> bodies, FlatPlates.Body body, int source, bool bent)
        {
            bodies.Add(body);
            _source.Add(source);
            _bent.Add(bent);
        }

        // One flat surface has only one side. Seen from above when it lies level and nobody chose.
        private static void Surface(FlatPlates.Body body, double tolerance)
        {
            if (body.Geometry is Mesh || body.Geometry is SubD)
                return;

            using (Brep brep = FlatPlates.AsBrep(body.Geometry))
            {
                if (brep == null || brep.Faces.Count != 1 || !brep.Faces[0].IsPlanar(tolerance))
                    return;

                Curve[] loops = FlatPlates.Loops(brep.Faces[0]);

                if (loops.Any(l => l == null || !l.IsClosed))
                    return;

                Vector3d normal = brep.Faces[0]
                    .NormalAt(brep.Faces[0].Domain(0).Mid, brep.Faces[0].Domain(1).Mid);

                if (body.Up.IsValid ? normal * body.Up < 0 : !body.On.IsValid && normal.Z < -0.5)
                    normal = -normal;

                body.Geometry = null;
                body.On = Point3d.Unset;
                body.Rings = loops;
                body.Up = normal;
            }
        }

        // A sheet folded or bent out of its plane fills little of its height. An open body has no
        // volume: then its height decides. Equal parts built the same way are tested once.
        private static bool Folded(
            FlatPlates plates,
            int body,
            int number,
            GeometryBase geometry,
            Dictionary<string, bool> tested
        )
        {
            if (plates.States[body] != FlatPlates.READ_FROM_ABOVE || geometry == null)
                return false;

            const double FILLED = 0.25;
            const double HIGH = 0.2;
            FlatPlates.Part part = plates.Parts[number];
            Mesh mesh = geometry as Mesh;

            using (Brep brep = FlatPlates.AsBrep(geometry))
            {
                string kind =
                    number
                    + (
                        mesh != null
                            ? " mesh " + mesh.Vertices.Count + " " + mesh.Faces.Count
                            : " "
                                + brep.Vertices.Count
                                + " "
                                + brep.Edges.Count
                                + " "
                                + brep.Faces.Count
                    );

                if (tested.TryGetValue(kind, out bool folded))
                    return folded;

                double height = plates.Thickness[part.Group];
                double volume = 0;

                if (mesh != null)
                    volume = mesh.IsClosed ? Volume(mesh) : 0;
                else if (brep.IsSolid)
                    volume = Volume(
                        Mesh.CreateFromBrep(brep, MeshingParameters.Coarse) ?? new Mesh[0]
                    );

                if (volume > 0)
                    folded = volume < FILLED * part.Area * height;
                else
                    folded = height > HIGH * Math.Sqrt(part.Area);

                tested[kind] = folded;

                return folded;
            }
        }

        // About right is enough: the exact volume of a Brep takes long.
        private static double Volume(params Mesh[] meshes)
        {
            double sum = 0;

            foreach (Mesh m in meshes)
            foreach (MeshFace f in m.Faces)
            {
                Vector3d a = m.Vertices.Point3dAt(f.A) - meshes[0].Vertices.Point3dAt(0);
                Vector3d b = m.Vertices.Point3dAt(f.B) - meshes[0].Vertices.Point3dAt(0);
                Vector3d c = m.Vertices.Point3dAt(f.C) - meshes[0].Vertices.Point3dAt(0);
                Vector3d d = m.Vertices.Point3dAt(f.D) - meshes[0].Vertices.Point3dAt(0);
                sum += Vector3d.CrossProduct(a, b) * c + Vector3d.CrossProduct(a, c) * d;
            }

            return Math.Abs(sum) / 6;
        }

        // The flat parts of a bent one, or null. Of a solid its larger side is unrolled: the
        // smaller one would come out too short.
        private static List<FlatPlates.Body> Unrolled(
            FlatPlates.Body body,
            double tolerance,
            string unit,
            ref string why
        )
        {
            GeometryBase skin = body.Geometry;
            double thickness = 0;

            if (skin is Mesh)
                return null;

            using (Brep brep = FlatPlates.AsBrep(skin))
            {
                if (brep == null)
                    return null;

                if (brep.IsSolid)
                {
                    var skins = Skins(brep)
                        .Select(faces => brep.DuplicateSubBrep(faces))
                        .Where(s => s != null)
                        .Select(s => new { Brep = s, Area = s.GetArea() })
                        .OrderByDescending(s => s.Area)
                        .ToList();

                    if (
                        skins.Count < 2
                        || skins[1].Area < 0.5 * skins[0].Area
                        || skins[0].Brep.Faces.All(f => f.IsPlanar(tolerance))
                    )
                        return null;

                    skin = skins[0].Brep;
                    thickness = 2 * Math.Abs(brep.GetVolume()) / (skins[0].Area + skins[1].Area);
                }
                else
                    skin = brep.DuplicateBrep();
            }

            UnrollRhino made = UnrollRhino.Run(
                skin,
                null,
                null,
                null,
                null,
                new UnrollRhino.Options { FileTolerance = tolerance, Unit = unit }
            );

            if (made == null || made.Breps.Count == 0 || made.Problems.Count > 0)
            {
                why = made?.Problems.FirstOrDefault() ?? why;
                return null;
            }

            List<FlatPlates.Body> parts = made
                .Breps.Select(b => new FlatPlates.Body
                {
                    Rings = FlatPlates.Loops(b.Faces[0]),
                    Up = Vector3d.ZAxis,
                    Thickness = thickness,
                    Kind = body.Kind,
                })
                .ToList();

            for (int k = 0; k < parts.Count; k++)
                parts[k].Engravings = made
                    .Creases.Where(c =>
                        made.Breps[k]
                            .ClosestPoint(c.PointAtNormalizedLength(0.5))
                            .DistanceTo(c.PointAtNormalizedLength(0.5)) <= tolerance
                    )
                    .ToArray();

            return parts;
        }

        // Faces that run into each other smoothly.
        private static IEnumerable<int[]> Skins(Brep brep)
        {
            HashSet<int> done = new HashSet<int>();

            foreach (BrepFace first in brep.Faces)
            {
                if (!done.Add(first.FaceIndex))
                    continue;

                List<int> skin = new List<int> { first.FaceIndex };

                for (int i = 0; i < skin.Count; i++)
                    foreach (
                        int e in brep.Faces[skin[i]]
                            .AdjacentEdges()
                            .Where(e =>
                                brep.Edges[e].IsSmoothManifoldEdge(Rhino.RhinoMath.ToRadians(2))
                            )
                    )
                    foreach (int f in brep.Edges[e].AdjacentFaces())
                        if (done.Add(f))
                            skin.Add(f);

                yield return skin.ToArray();
            }
        }

        private void Tell(IList<Item> items, Options options)
        {
            void Say(List<string> to, Func<int, bool> which, string text)
            {
                int[] found = Enumerable.Range(0, Source.Length).Where(which).ToArray();

                if (found.Length > 0)
                    to.Add(
                        string.Format(
                            text,
                            Number(found.Length, "part"),
                            FlatPlates.List(
                                found.Select(b => Source[b]).Distinct().ToList(),
                                i => items[i].Shown
                            )
                        )
                    );
            }

            foreach (IGrouping<string, int> reason in LeftOut.GroupBy(l => l.Value, l => l.Key))
                Warnings.Add(
                    "Left out, "
                        + reason.Key
                        + ": "
                        + FlatPlates.List(reason.OrderBy(i => i).ToList(), i => items[i].Shown)
                        + "."
                );

            foreach (
                IGrouping<string, KeyValuePair<Point3d, string>> kind in Marks.GroupBy(m => m.Value)
            )
                (Array.IndexOf(MARK_TEXTS, kind.Key) < REPAIRED ? Remarks : Warnings).Add(
                    kind.Key == PAPER ? PAPER
                    : kind.Key == FRAMED ? FRAMED + ". Keep Notes = yes keeps it."
                    : kind.Count()
                        + " x "
                        + kind.Key
                        + (
                            kind.Key == DASHED
                                ? string.Format(
                                    CultureInfo.InvariantCulture,
                                    ": gaps of about {0}, set Close Gaps to {0}.",
                                    _dashes
                                )
                                : "."
                        )
                );

            Say(
                Warnings,
                b => Plates.Sides[b].Turned,
                "Copies only when turned over, {0}: {1}. Mark the side that is up if it matters."
            );
            Say(
                Warnings,
                b => Plates.Sides[b].MarksBelow,
                "Pockets on both sides, only the upper side is engraved: {1}."
            );
            Say(
                Warnings,
                b => Plates.Sides[b].NotFound,
                "No flat side where one was chosen, the default is used: {1}."
            );
            Say(
                Remarks,
                b => Bent[b],
                "Laid flat by Unroll, without an allowance for bending: {1}."
            );
            // The outline that is cut is the larger one, or with the outline of the flat side alone
            // the one of that side.
            double slant = Plates.Sides.Select(s => s.Slant).DefaultIfEmpty(0).Max();
            Say(
                Remarks,
                b => Plates.Sides[b].Slant > 0,
                "Slanted edges up to "
                    + slant.ToString("0.#", CultureInfo.InvariantCulture)
                    + " degrees, {0}: {1}. "
                    + (
                        options.FaceOutline
                            ? "Cut upright they do not have this slope."
                            : "Cut upright they are too large."
                    )
            );
            Say(
                Remarks,
                b => Plates.Slanted.Contains(b) && !(Plates.Sides[b].Slant > 0),
                "Rounded or chamfered edges, the larger outline is used: {1}."
            );
        }

        public static string Number(int n, string what) => n + " " + what + (n == 1 ? "" : "s");

        public string Report(int items) =>
            string.Join(
                "\n",
                new[]
                {
                    Number(Source.Length, "part")
                        + " from "
                        + Number(items, "object")
                        + ", "
                        + Plates.Parts.Count
                        + " different.",
                }
                    .Concat(Warnings)
                    .Concat(Remarks)
            );

        // The side of a body that lies up, in the model: its outline and an arrow. Empty for bent
        // parts.
        private Curve[] SideUp(int body)
        {
            FlatPlates.Part part = Plates.Parts.FirstOrDefault(p => p.Solids.Contains(body));

            if (part == null || Bent[body] || _drawn[body] || Plates.Sides[body].Loops.Length == 0)
                return new Curve[0];

            Vector3d up = Plates.Sides[body].Up;
            Vector3d across;

            if (part.Moves[Array.IndexOf(part.Solids, body)].TryGetInverse(out Transform back))
                across = back * Vector3d.XAxis;
            else
                across = Vector3d.XAxis;

            Point3d from = back * (part.Spot + Plates.Thickness[part.Group] * Vector3d.ZAxis);
            double size = 0.2 * Math.Sqrt(part.Area);
            Point3d tip = from + size * up;
            Point3d low = tip - 0.3 * size * up;

            return Plates
                .Sides[body]
                .Loops.Select(l => (Curve)new PolylineCurve(l))
                .Concat(
                    new[]
                    {
                        new PolylineCurve(
                            new[]
                            {
                                from,
                                tip,
                                low + 0.15 * size * across,
                                tip,
                                low - 0.15 * size * across,
                            }
                        ),
                    }
                )
                .ToArray();
        }

        // Preview of Grasshopper 1 and the command: the sides that lie up, and the places to look
        // at.
        public void Draw(Rhino.Display.DisplayPipeline display)
        {
            foreach (Curve c in SidesUp())
                display.DrawCurve(c, MARK_COLOUR, 2);

            foreach (KeyValuePair<Point3d, string> mark in Marks)
                display.DrawPoint(mark.Key, Rhino.Display.PointStyle.X, 5, MARK_COLOUR);
        }

        public BoundingBox Bounds()
        {
            BoundingBox box = new BoundingBox(Marks.Select(m => m.Key));

            foreach (Curve c in SidesUp())
                box.Union(c.GetBoundingBox(false));

            return box;
        }

        public Curve[] SidesUp() =>
            _shown ?? (_shown = Enumerable.Range(0, Source.Length).SelectMany(SideUp).ToArray());

        private Curve[] _shown;
        public static readonly System.Drawing.Color MARK_COLOUR = System.Drawing.Color.FromArgb(
            0xD8,
            0x1B,
            0x60
        ); // on dark and on light views

        // ---- the side a user marked -------------------------------------------------------------

        // The number of the face, its share of the whole area, and where it was. Number and share
        // stay when the object is moved, turned, copied, mirrored or scaled; after an edit the
        // share differs, or the number leads to another side at the same place.
        public static string SideText(GeometryBase geometry, Point3d near)
        {
            if (
                !Sides(
                    geometry,
                    -1,
                    near,
                    out int face,
                    out double share,
                    out Point3d at,
                    out Vector3d up
                )
            )
                return null;

            return string.Join(
                ";",
                new[] { face, share, at.X, at.Y, at.Z, up.X, up.Y, up.Z }.Select(v =>
                    v.ToString("R", CultureInfo.InvariantCulture)
                )
            );
        }

        // Null when the marked side is there, else what is wrong.
        public static string ReadSide(
            GeometryBase geometry,
            string text,
            double tolerance,
            out Point3d on,
            out Vector3d up
        )
        {
            const string GONE =
                "the marked side is gone since the object was edited, the default is used";
            on = Point3d.Unset;
            up = Vector3d.Unset;
            double[] v = new double[8];
            string[] parts = text.Split(';');

            if (
                parts.Length != 8
                || !Enumerable
                    .Range(0, 8)
                    .All(k =>
                        double.TryParse(
                            parts[k],
                            NumberStyles.Float,
                            CultureInfo.InvariantCulture,
                            out v[k]
                        )
                    )
            )
                return GONE;

            if (
                !Sides(
                    geometry,
                    (int)v[0],
                    Point3d.Unset,
                    out _,
                    out double share,
                    out Point3d at,
                    out Vector3d normal
                )
                || Math.Abs(share - v[1]) > 1e-4 * v[1]
            )
                return GONE;

            on = at;
            up = normal;
            Point3d was = new Point3d(v[2], v[3], v[4]);
            Vector3d wasUp = new Vector3d(v[5], v[6], v[7]);

            // The place where it was still belongs to a side, but to another one: the object was turned in place, or its faces were numbered anew.
            if (
                Sides(
                    geometry,
                    -1,
                    was,
                    out int other,
                    out _,
                    out Point3d there,
                    out Vector3d thereUp
                )
                && there.DistanceTo(was) <= 10 * tolerance
                && thereUp * wasUp > 0.999
                && Math.Abs((at - there) * thereUp) + (1 - normal * thereUp) * at.DistanceTo(there)
                    > 10 * tolerance
            )
                return "the marked side was found, but another side lies where it was. Mark it again if this is wrong";

            return null;
        }

        public static bool PointOn(Brep face, out Point3d at) =>
            Sides(face, 0, Point3d.Unset, out _, out _, out at, out _);

        public static bool SameSide(GeometryBase geometry, string a, string b, double tolerance)
        {
            ReadSide(geometry, a, tolerance, out Point3d p, out Vector3d up);
            ReadSide(geometry, b, tolerance, out Point3d q, out Vector3d other);

            return up.IsValid
                && other.IsValid
                && up * other > 0.999
                && Math.Abs((p - q) * up) <= 10 * tolerance;
        }

        // The face with this number, or the flat one nearest to a point: its share of the area, a point on it and the way it looks.
        private static bool Sides(
            GeometryBase geometry,
            int number,
            Point3d near,
            out int face,
            out double share,
            out Point3d at,
            out Vector3d up
        )
        {
            face = number;
            share = 0;
            at = Point3d.Unset;
            up = Vector3d.Unset;

            if (geometry is Mesh mesh)
            {
                if (number < 0)
                    face = mesh.ClosestMeshPoint(near, 0)?.FaceIndex ?? -1;

                if (face < 0 || face >= mesh.Faces.Count)
                    return false;

                double Area(MeshFace f)
                {
                    Point3d a = mesh.Vertices.Point3dAt(f.A);
                    Point3d b = mesh.Vertices.Point3dAt(f.B);
                    Point3d c = mesh.Vertices.Point3dAt(f.C);
                    Point3d d = mesh.Vertices.Point3dAt(f.D);

                    return 0.5
                        * (
                            Vector3d.CrossProduct(b - a, c - a).Length
                            + Vector3d.CrossProduct(c - a, d - a).Length
                        );
                }
                MeshFace m = mesh.Faces[face];
                share = Area(m) / mesh.Faces.Sum(Area);
                at =
                    (Point3d)(
                        (Vector3d)mesh.Vertices.Point3dAt(m.A)
                        + (Vector3d)mesh.Vertices.Point3dAt(m.B)
                        + (Vector3d)mesh.Vertices.Point3dAt(m.C)
                    ) / 3;
                up = Vector3d.CrossProduct(
                    mesh.Vertices.Point3dAt(m.B) - mesh.Vertices.Point3dAt(m.A),
                    mesh.Vertices.Point3dAt(m.C) - mesh.Vertices.Point3dAt(m.A)
                );

                return up.Unitize();
            }

            using (Brep brep = FlatPlates.AsBrep(geometry))
            {
                if (brep == null)
                    return false;

                if (brep.SolidOrientation == BrepSolidOrientation.Inward)
                    brep.Flip();

                if (number < 0)
                {
                    // On an edge two faces are equally near: the first one.
                    if (
                        !brep.ClosestPoint(
                            near,
                            out _,
                            out ComponentIndex on,
                            out _,
                            out _,
                            0,
                            out _
                        )
                    )
                        return false;

                    if (on.ComponentIndexType == ComponentIndexType.BrepFace)
                        face = on.Index;
                    else
                        face = (
                            on.ComponentIndexType == ComponentIndexType.BrepEdge
                                ? new[] { on.Index }
                                : brep.Vertices[on.Index].EdgeIndices()
                        )
                            .SelectMany(e => brep.Edges[e].AdjacentFaces())
                            .DefaultIfEmpty(-1)
                            .Min();
                }

                if (face < 0 || face >= brep.Faces.Count)
                    return false;

                BrepFace own = brep.Faces[face];

                if (!own.IsPlanar())
                    return false;

                double all = brep.GetArea();

                using (Brep alone = own.DuplicateFace(false))
                    share = all > 0 ? alone.GetArea() / all : 0;

                const int GRID = 9;

                for (int k = 0; k < GRID * GRID && !at.IsValid; k++)
                {
                    // from the middle outwards
                    double u = own.Domain(0)
                        .ParameterAt((k / GRID + 5) % GRID / (double)GRID + 0.5 / GRID);
                    double v = own.Domain(1)
                        .ParameterAt((k % GRID + 5) % GRID / (double)GRID + 0.5 / GRID);

                    if (own.IsPointOnFace(u, v) == PointFaceRelation.Interior)
                        at = own.PointAt(u, v);
                }

                if (!at.IsValid)
                    at = own.OuterLoop.To3dCurve().PointAtStart;

                up = own.NormalAt(own.Domain(0).Mid, own.Domain(1).Mid);

                return up.Unitize();
            }
        }

        // Blocks become the objects inside of them, where they stand. from: the item every new one comes from.
        public static List<Item> Explode(IList<Item> items, Rhino.RhinoDoc doc, out List<int> from)
        {
            List<Item> result = new List<Item>();
            from = new List<int>();

            for (int i = 0; i < items.Count; i++)
                foreach (
                    GeometryBase g in items[i].Geometry == null
                        ? new GeometryBase[0]
                        : Explode(items[i].Geometry, doc)
                )
                {
                    bool block = !ReferenceEquals(g, items[i].Geometry);
                    result.Add(
                        new Item
                        {
                            Geometry = g,
                            Name = items[i].Name,
                            Shown = items[i].Shown,
                            Side = block ? null : items[i].Side,
                            On = block ? Point3d.Unset : items[i].On,
                            Up = block ? Vector3d.Unset : items[i].Up,
                        }
                    );
                    from.Add(i);
                }

            return result;
        }

        private static IEnumerable<GeometryBase> Explode(GeometryBase geometry, Rhino.RhinoDoc doc)
        {
            if (!(geometry is InstanceReferenceGeometry block))
                return new[] { geometry };

            Rhino.DocObjects.RhinoObject[] inside = doc
                ?.InstanceDefinitions.FindId(block.ParentIdefId)
                ?.GetObjects();

            if (inside == null)
                return new GeometryBase[0];

            return inside
                .SelectMany(o => Explode(o.Geometry, doc))
                .Select(g =>
                {
                    GeometryBase own = g.Duplicate();
                    own.Transform(block.Xform);
                    return own;
                });
        }
    }
}
