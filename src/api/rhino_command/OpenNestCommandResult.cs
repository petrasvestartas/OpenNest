using System;
using System.Collections.Generic;
using System.Linq;
using nest_rhino_lib;
using Rhino;
using Rhino.DocObjects;
using Rhino.Geometry;

namespace opennest_commands
{
    // The layers and attributes of the result.
    public partial class OpenNestCommand
    {
        // ---- layers ----
        internal static int EnsureLayer(
            RhinoDoc doc,
            string name,
            Guid parentId,
            System.Drawing.Color? color
        )
        {
            foreach (Layer lay in doc.Layers)
            {
                if (lay.IsDeleted)
                    continue;

                if (
                    string.Equals(lay.Name, name, StringComparison.Ordinal)
                    && lay.ParentLayerId == parentId
                )
                    return lay.Index;
            }

            Layer L = new Layer { Name = name, ParentLayerId = parentId };

            if (color.HasValue)
                L.Color = color.Value;

            return doc.Layers.Add(L);
        }

        // Sublayer (under parent) that is a COPY of the source object's original layer — same name
        // AND colour — so the original layer structure and colours are preserved and by-layer
        // objects display correctly.
        internal static int SubLayerForSource(RhinoDoc doc, int parentIndex, ObjectAttributes src)
        {
            Layer parent = doc.Layers.FindIndex(parentIndex);
            string srcName = "Default";
            System.Drawing.Color? srcColor = null;

            try
            {
                Layer sl;

                if (src != null)
                    sl = doc.Layers.FindIndex(src.LayerIndex);
                else
                    sl = null;

                if (sl != null)
                {
                    if (!string.IsNullOrEmpty(sl.Name))
                        srcName = sl.Name;

                    srcColor = sl.Color;
                }
            }
            catch { }

            return EnsureLayer(doc, srcName, parent != null ? parent.Id : Guid.Empty, srcColor);
        }

        private static ObjectAttributes DupAttr(ObjectAttributes a) =>
            a != null ? a.Duplicate() : new ObjectAttributes();

        // The attributes of a source object on a layer of the result: on a sublayer named as its
        // own layer, or for a laser on the layer itself and in its colour.
        private static ObjectAttributes ResultAttr(
            RhinoDoc doc,
            ObjectAttributes source,
            int parentLayer
        )
        {
            ObjectAttributes at = DupAttr(source);

            if (s_laser)
                at.LayerIndex = parentLayer;
            else
                at.LayerIndex = SubLayerForSource(doc, parentLayer, source);

            if (!s_laser)
                return at;

            at.ColorSource = ObjectColorSource.ColorFromLayer;
            at.PlotColorSource = ObjectPlotColorSource.PlotColorFromLayer;

            return at;
        }

        // Writes on an object that this command made it, see command_result. The rests get no mark:
        // they are kept.
        private static ObjectAttributes Marked(long run, ObjectAttributes at)
        {
            at.ObjectId = Guid.NewGuid();
            at.SetUserString(command_result.MARK, command_result.mark(run, at.ObjectId));

            return at;
        }

        private static HashSet<Guid> LastResult(RhinoDoc doc)
        {
            ObjectEnumeratorSettings all = new ObjectEnumeratorSettings
            {
                NormalObjects = true,
                LockedObjects = true,
                HiddenObjects = true,
            };
            return command_result.last_run(
                doc.Objects.GetObjectList(all)
                    .Select(o => new KeyValuePair<Guid, string>(
                        o.Id,
                        o.Attributes.GetUserString(command_result.MARK)
                    ))
            );
        }

        // Add any geometry type to the doc with attributes (preserves color/material/name/groups in
        // `at`).
        private static Guid AddGeometry(RhinoDoc doc, GeometryBase g, ObjectAttributes at)
        {
            switch (g)
            {
                case Curve c:
                    return doc.Objects.AddCurve(c, at);
                case Brep b:
                    return doc.Objects.AddBrep(b, at);
                case Mesh m:
                    return doc.Objects.AddMesh(m, at);
                case Extrusion e:
                    return doc.Objects.AddExtrusion(e, at);
                case SubD sd:
                    return doc.Objects.AddSubD(sd, at);
                case Surface s:
                    return doc.Objects.AddSurface(s, at);
                case Rhino.Geometry.Point p:
                    return doc.Objects.AddPoint(p.Location, at);
                case PointCloud pc:
                    return doc.Objects.AddPointCloud(pc, at);
                case TextEntity t:
                    return doc.Objects.AddText(t, at);
                case Hatch h:
                    return doc.Objects.AddHatch(h, at);
                default:
                    try
                    {
                        return doc.Objects.Add(g, at);
                    }
                    catch
                    {
                        return Guid.Empty;
                    }
            }
        }
    }
}
