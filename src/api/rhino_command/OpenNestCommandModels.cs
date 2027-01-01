using System;
using System.Collections.Generic;
using System.Linq;
using nest_rhino_lib;
using Rhino;
using Rhino.DocObjects;
using Rhino.Geometry;

namespace opennest_commands
{
    // Solids and surfaces laid flat, sheets by thickness, and labels.
    public partial class OpenNestCommand
    {
        // Counts and selects the picked objects that lie in no part.
        private static void ShowMissed(RhinoDoc doc, List<Pick> missed)
        {
            int curves = missed.Count(p => p.Geom is Curve),
                texts = missed.Count(p => p.Geom is AnnotationBase || p.Geom is TextDot),
                points = missed.Count(p => p.Geom is Rhino.Geometry.Point || p.Geom is PointCloud);
            string told = command_result.in_no_part(
                curves,
                texts,
                points,
                missed.Count - curves - texts - points
            );

            if (told == null)
                return;

            foreach (Pick p in missed)
                doc.Objects.Select(p.Id);

            doc.Views.Redraw();
            RhinoApp.WriteLine("OpenNest: " + told);
        }

        private static bool IsSolid(GeometryBase g) =>
            g is Brep b ? b.IsSolid
            : g is Extrusion e ? e.IsSolid
            : g is SubD s && s.IsSolid;

        // The picked models to unroll: polysurfaces and curved surfaces that do not lie flat in the
        // drawing. NotPlates leaves out the solids that are flat plates.
        private static List<Pick> Models(RhinoDoc doc, List<Pick> picks)
        {
            if (s_unroll == 0)
                return new List<Pick>();

            List<Pick> models = picks
                .Where(p =>
                {
                    Brep b = AsBrep(p.Geom);
                    BoundingBox box = p.Geom.GetBoundingBox(true);
                    return b != null
                        && box.Max.Z - box.Min.Z > doc.ModelAbsoluteTolerance
                        && (b.Faces.Count > 1 || !b.Faces[0].IsPlanar());
                })
                .ToList();
            List<Pick> solids = models.Where(p => IsSolid(p.Geom)).ToList();

            if (s_unroll == 2 || solids.Count == 0)
                return models;

            OpenNestCore.FlatPlates plates = OpenNestCore.FlatPlates.Run(
                solids.Select(p => p.Geom).ToList(),
                null,
                doc.ModelAbsoluteTolerance,
                0,
                false
            );

            return models.Except(solids.Where((p, i) => plates.Problems[i] == null)).ToList();
        }

        private static Brep AsBrep(GeometryBase g) =>
            g is Brep b ? b
            : g is Extrusion e ? e.ToBrep(true)
            : g is Surface s ? s.ToBrep()
            : null;

        // Unrolls the models with what is drawn on them, as the component Unroll. Returns the
        // objects that lie on a model.
        private static List<Pick> LayFlat(
            List<Pick> models,
            List<Pick> picks,
            List<Pick> solids,
            List<Pick> missed,
            out List<Part> flat
        )
        {
            flat = new List<Part>();
            List<Pick> taken = new List<Pick>();

            if (models.Count == 0)
                return taken;

            BoundingBox all = BoundingBox.Empty;

            foreach (Pick p in picks)
                all.Union(p.Geom.GetBoundingBox(false));

            double row = all.Max.X + 0.05 * all.Diagonal.Length;
            int folds = 0;

            foreach (Pick model in models)
            {
                Brep brep = AsBrep(model.Geom);
                double near = Math.Max(
                    10 * outline_input.sampling_tolerance(),
                    1e-4 * brep.GetBoundingBox(false).Diagonal.Length
                );
                bool On(Pick p) =>
                    Places(p.Geom).All(q => brep.ClosestPoint(q).DistanceTo(q) <= near);
                List<Pick> own = picks
                    .Except(models)
                    .Except(solids)
                    .Except(taken)
                    .Where(p =>
                        !(p.Geom is Brep || p.Geom is Surface || p.Geom is SubD || p.Geom is Mesh)
                        && On(p)
                    )
                    .ToList();
                taken.AddRange(own);
                // Everything that is no curve goes along by a frame of three points.
                List<Pick> curves = own.Where(p => p.Geom is Curve).ToList();
                List<Pick> others = own.Except(curves).ToList();
                List<Point3d[]> frames = others.Select(p => Frame(p.Geom)).ToList();
                OpenNestCore.UnrollRhino.Options options = new OpenNestCore.UnrollRhino.Options
                {
                    FileTolerance = outline_input.sampling_tolerance(),
                    Unit = OpenNestCore.UnrollRhino.UnitName(RhinoDoc.ActiveDoc),
                    StartX = row,
                };
                OpenNestCore.UnrollRhino made = OpenNestCore.UnrollRhino.Run(
                    brep,
                    curves.Select(p => (Curve)p.Geom),
                    frames.SelectMany(f => f),
                    null,
                    null,
                    options
                );

                foreach (string told in made.Remarks.Concat(made.Problems))
                    RhinoApp.WriteLine("OpenNest: Unroll: " + told);

                if (made.Breps.Count == 0)
                {
                    missed.Add(model);
                    missed.AddRange(own);
                    continue;
                }

                row = made.NextX;

                List<Part> parts = made
                    .Breps.Select(b => GeometryToOutlines(b))
                    .Where(o => o.Count > 0)
                    .Select(o => new Part
                    {
                        Rings = o.ToArray(),
                        Outer = LargestRing(o),
                        Attr = model.Attr,
                        PickIndex = picks.IndexOf(model),
                    })
                    .ToList();
                flat.AddRange(parts);
                // What lies along the outline has no part: it is cut there anyway.
                void Give(GeometryBase g, ObjectAttributes attr, bool fold) =>
                    FindOwnerPart(parts, g)
                        ?.Attrs.Add(
                            new Pick
                            {
                                Geom = g,
                                Attr = attr,
                                Fold = fold,
                            }
                        );

                for (int i = 0; i < made.Curves.Count; i++)
                    Give(made.Curves[i], curves[made.CurveOf[i]].Attr, false);

                foreach (Curve crease in made.Creases)
                    Give(crease, model.Attr, true);

                folds += made.Creases.Count;
                missed.AddRange(curves.Where((p, i) => !made.CurveOf.Contains(i)));

                for (int i = 0; i < others.Count; i++)
                {
                    Point3d[] to = Enumerable
                        .Range(0, made.Points.Count)
                        .Where(k => made.PointOf[k] / 3 == i)
                        .Select(k => made.Points[k])
                        .ToArray();

                    if (to.Length < 3)
                    {
                        missed.Add(others[i]);
                        continue;
                    }

                    GeometryBase g = others[i].Geom.Duplicate();
                    g.Transform(
                        Transform.PlaneToPlane(
                            new Plane(frames[i][0], frames[i][1], frames[i][2]),
                            new Plane(to[0], to[1], to[2])
                        )
                    );
                    Give(g, others[i].Attr, false);
                }
            }

            RhinoApp.WriteLine(
                $"OpenNest: {models.Count} model(s) laid flat, {flat.Count} part(s) with {folds} fold line(s)."
            );

            return taken;
        }

        // Points of an object, to see whether it lies on a model.
        private static IEnumerable<Point3d> Places(GeometryBase g) =>
            g is Curve c
                ? Enumerable.Range(0, 9).Select(k => c.PointAt(c.Domain.ParameterAt(k / 8.0)))
                : new[] { RepPoint(g) };

        // The place of a text, hatch or point and a step along its two directions.
        private static Point3d[] Frame(GeometryBase g)
        {
            Plane plane;

            if (g is AnnotationBase a)
                plane = a.Plane;
            else if (g is Hatch h)
                plane = h.Plane;
            else
                plane = Plane.WorldXY;

            Point3d at = RepPoint(g);
            double step = Math.Max(
                0.01 * g.GetBoundingBox(false).Diagonal.Length,
                10 * outline_input.sampling_tolerance()
            );

            return new[] { at, at + step * plane.XAxis, at + step * plane.YAxis };
        }

        // The plates among the solids as parts, thinnest first. Plates with different names stay
        // parts of their own.
        private static OpenNestCore.FlatPlates AddPlates(
            RhinoDoc doc,
            List<Pick> solids,
            List<Pick> picks,
            List<Part> parts
        )
        {
            if (solids.Count == 0)
                return null;

            string Name(int i) =>
                string.IsNullOrWhiteSpace(solids[i].Attr?.Name) ? null : solids[i].Attr.Name;
            List<string> kinds = new List<string> { "" };

            foreach (
                string name in solids.Select((s, i) => Name(i)).Where(n => n != null).Distinct()
            )
                kinds.Add(name);

            OpenNestCore.FlatPlates plates = OpenNestCore.FlatPlates.Run(
                solids.Select(s => s.Geom).ToList(),
                solids.Select((s, i) => kinds.IndexOf(Name(i) ?? "")).ToArray(),
                doc.ModelAbsoluteTolerance,
                0,
                false
            );
            string Shown(int i) => Name(i) ?? (picks.IndexOf(solids[i]) + 1).ToString();

            foreach (string text in new[] { plates.LeftOutText(Shown), plates.SlantedText(Shown) })
                if (text != null)
                    RhinoApp.WriteLine("OpenNest: " + text);

            for (int g = 0; g < plates.Thickness.Length; g++)
                foreach (OpenNestCore.FlatPlates.Part p in plates.Parts.Where(p => p.Group == g))
                    parts.Add(
                        new Part
                        {
                            Rings = p.Rings,
                            Outer = p.Rings[0],
                            Attr = solids[p.Solids[0]].Attr,
                            PickIndex = picks.IndexOf(solids[p.Solids[0]]),
                            Solids = p.Solids.Select(i => solids[i]).ToList(),
                            Plate = p,
                        }
                    );

            return plates;
        }

        // The sheets as drawn for every batch, where the solver puts them. used: the sheets the
        // solver gets.
        private static nest_sheets FramesOfBatches(
            nest_sheets drawn,
            nest_sheets used,
            nest_geo geo,
            int[] batch,
            int batches
        )
        {
            OpenNestCore.NestJob job = new OpenNestCore.NestJob();
            job.AddSheets(0, used);
            job.AddGroups(geo, batch, null);
            nest_sheets frames = drawn.duplicate();
            List<Polyline[]> rings = OpenNestCore.NestJob.Usable(drawn);
            frames.sheets = Enumerable
                .Range(0, batches)
                .SelectMany(b =>
                {
                    Vector3d move = job.BatchMove(b);
                    return rings.Select(s =>
                        s.Select(r => OpenNestCore.NestJob.Moved(r, move)).ToArray()
                    );
                })
                .ToArray();

            return frames;
        }

        // The parts in the order of the solver, and for every part in the order they were picked
        // its name: the one of its Rhino object, or its number from 1.
        private static List<OpenNestCore.PartLabels.Part> NamedParts(
            nest_geo geo,
            List<Part> parts,
            Dictionary<int, int> counterToPart,
            out string[] names
        )
        {
            List<int> order = parts.Select(p => p.PickIndex).OrderBy(k => k).ToList();
            names = new string[parts.Count];

            foreach (Part part in parts)
            {
                int number = order.IndexOf(part.PickIndex);

                if (string.IsNullOrWhiteSpace(part.Attr?.Name))
                    names[number] = (number + 1).ToString();
                else
                    names[number] = part.Attr.Name;
            }

            return geo
                .boundary_sorted.Select(
                    (rings, i) =>
                    {
                        Part part = parts[counterToPart[rings[0].Item1]];
                        return new OpenNestCore.PartLabels.Part
                        {
                            Rings = part.Rings,
                            Markings = part.Attrs.Select(a => a.Geom).OfType<Curve>().ToArray(),
                            Number = order.IndexOf(part.PickIndex),
                            Copies = geo.xforms[i].Count,
                            Grain =
                                rings[0].Item1 < geo.grains.Count
                                    ? geo.grains[rings[0].Item1]
                                    : double.NaN,
                        };
                    }
                )
                .ToList();
        }

        // The label of every placed part, by part and copy.
        private static Dictionary<(int, int), Curve[]> Labels(
            RhinoDoc doc,
            nest_geo geo,
            List<OpenNestCore.PartLabels.Part> parts,
            string[] names
        )
        {
            OpenNestCore.PartLabels result = OpenNestCore.PartLabels.Run(
                parts,
                geo.xforms,
                names,
                0,
                0,
                false,
                doc.ModelAbsoluteTolerance
            );

            if (result.TooSmall.Count > 0)
                RhinoApp.WriteLine(
                    "OpenNest: too small for a label: " + string.Join(", ", result.TooSmall) + "."
                );

            return result.Items.ToDictionary(l => (l.Part, l.Copy), l => l.Curves);
        }
    }
}
