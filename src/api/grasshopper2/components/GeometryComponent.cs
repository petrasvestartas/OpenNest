using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.Parameters.Standard;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using Grasshopper2.Undo;
using GrasshopperIO;
using nest_rhino_lib;
using Rhino.Geometry;
using Path = Grasshopper2.Data.Path;

namespace opennest_gh2.components
{
    // What Geometry and Geometry (Surfaces) share: all inputs but the first, and the parts made
    // from them.
    public abstract class PartsComponent : Component
    {
        protected PartsComponent(Nomen nomen)
            : base(nomen) { }

        protected PartsComponent(IReader reader)
            : base(reader) { }

        private const int SIMPLIFY = 1;
        private const int HULL = 2;
        private const int COPIES = 3;
        private const int OFFSET = 4;
        private const int ROTATIONS = 5;
        private const string KEEP_ORDER = "Keep Order";
        private const string ATTRIBUTES = "Attributes";
        private const string GRAIN = "Grain";
        private const string NOT_OPPOSITE = "Not Opposite";

        // By name: components saved before Keep Order existed do not have that input.
        private int IndexOfInput(string name) =>
            Parameters.Inputs.ToList().FindIndex(p => p.Nomen.Name == name);

        private int FirstAttributes => IndexOfInput(ATTRIBUTES);

        protected static void AddSharedInputs(
            InputAdder inputs,
            string simplifyCode,
            bool keepOrder,
            string attributesInfo
        )
        {
            inputs
                .AddNumber(
                    "Simplify",
                    simplifyCode,
                    "0 = keep all vertices (default); x>0 = simplify, curves are divided into pieces of about this length (faster; keep it small compared with the notches other parts must fit into); x<0 = automatic, straight runs are merged.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddBoolean(
                    "Hull",
                    "H",
                    "Replace each part's NESTING boundary with its convex hull: faster, but it closes all notches.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(false);
            inputs
                .AddInteger(
                    "Copies",
                    "C",
                    "Copies per part (one value, or one per part). In a flat list of outlines, holes do not count.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(1);
            inputs
                .AddNumber(
                    "Offset",
                    "O",
                    "Nesting clearance (model units; 0 = off). Outer grows / holes shrink by this value, so the gap between two parts is 2 x Offset — the ORIGINAL curves are still what get placed/output.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddInteger(
                    "Rotations",
                    "R",
                    "OPTIONAL per-part rotation limit: one value for all parts, or one per part (a shorter list repeats). In a flat list of outlines, holes do not count.\n"
                        + "Empty / 0 = part inherits the solver's global Rotations setting (default).\n"
                        + "N > 0 = THIS part may only use N orientations (360/N degree steps); 1 = fixed, no rotation.\n"
                        + "Lets rectangular parts stay at 4 orientations while freeform parts rotate freely in ONE nest.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0);

            if (keepOrder)
                inputs
                    .AddBoolean(
                        KEEP_ORDER,
                        "K",
                        "Order of the parts in the output when the outlines come as a flat list.\nTrue = the order you supply them in.\nFalse = largest part first (default).\nA data tree always keeps your order. The solver still chooses the order of placing; for that, see its Input Order option.",
                        Access.Tree,
                        Requirement.MayBeMissing
                    )
                    .Set(false);

            AddGrain(inputs);
            inputs.AddGeneric(
                ATTRIBUTES,
                "A",
                attributesInfo + " Use the +/- on the component to add more Attributes inputs.",
                Access.Tree,
                Requirement.MayBeMissing
            );
        }

        internal static void AddGrain(InputAdder inputs)
        {
            inputs.AddNumber(
                GRAIN,
                GRAIN,
                opennest_2.InputTexts.GRAIN_LIST,
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddBoolean(
                    NOT_OPPOSITE,
                    NOT_OPPOSITE,
                    opennest_2.InputTexts.NOT_OPPOSITE,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(false);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Geometry", "G", "OpenNest parts (feed into a solver).");
            outputs.AddCurve("Borders", "B", "Outline border polylines per part.", Access.Twig);
        }

        // One entry per part; a part without curves is left out, but still counts for Copies, Rotations and Attributes.
        // paths: null when the parts come from a list. holesUnknown: every curve is an entry, holes are to be found.
        protected void SetParts(
            IDataAccess access,
            List<Curve[]> parts,
            IReadOnlyList<Path> paths,
            bool holesUnknown
        )
        {
            if (parts.All(p => p.Length == 0))
            {
                access.AddWarning("No parts", "There is no closed outline to nest.");
                return;
            }

            PartAttributes attributes = new PartAttributes(parts.Count);
            int first = FirstAttributes;

            for (int i = first; i < Parameters.InputCount; i++)
            {
                if (
                    !NestGh2Util.Tree(access, i, out Tree<GeometryBase> tree)
                    || tree.LeafCount == 0
                )
                    continue;

                if (holesUnknown)
                    attributes.AddToAll(i - first, tree);
                else if (!attributes.AddMatching(i - first, tree, paths))
                    access.AddWarning(
                        "Attributes left out",
                        "The branches of "
                            + Parameters.Input(i).Nomen.Name
                            + " do not match the parts."
                    );
            }

            access.Solution.Token.ThrowIfCancellationRequested();

            nest_geo geometry = nest_geo_util.geo_to_nest_geo(
                parts,
                NestGh2Util.All<int>(access, COPIES).Select(c => Math.Max(1, c)).ToList(),
                new List<double>
                {
                    NestGh2Util.First(access, SIMPLIFY, 0.0),
                    NestGh2Util.First(access, HULL, false) ? 1 : 0,
                },
                attributes.Items,
                !holesUnknown,
                NestGh2Util.All<int>(access, ROTATIONS),
                attributes.Ports,
                Parameters.InputCount - first
            );
            access.Solution.Token.ThrowIfCancellationRequested();

            if (geometry.input_note != null)
                access.AddRemark("One value per outline", geometry.input_note);

            int keepOrder = IndexOfInput(KEEP_ORDER);

            if (keepOrder > 0 && NestGh2Util.First(access, keepOrder, false))
                geometry.restore_input_order();

            int grain = IndexOfInput(GRAIN);
            int oneWay = IndexOfInput(NOT_OPPOSITE);

            if (grain > 0)
                geometry.set_grain(
                    NestGh2Util.All<double>(access, grain),
                    oneWay > 0 && NestGh2Util.First(access, oneWay, false)
                );

            double offset = NestGh2Util.First(access, OFFSET, 0.0);

            if (offset != 0)
                geometry.offset_nesting_boundary(offset);

            access.SetItem(0, geometry);
            access.SetTwig(
                1,
                NestGh2Util.Curves(
                    geometry.boundary_sorted.Select(part => part.Select(ring => ring.Item2))
                )
            );
        }

        // ---- the + and - of the Attributes inputs ----
        public override bool CanCreateParameter(Side side, int index) =>
            side == Side.Input && index > FirstAttributes;

        public override bool CanRemoveParameter(Side side, int index) =>
            side == Side.Input && index > FirstAttributes;

        public override void DoCreateParameter(Side side, int index, ActionList undo) =>
            Parameters.AddInput(
                new GenericParameter(ATTRIBUTES, "A", "", Access.Tree)
                {
                    Requirement = Requirement.MayBeMissing,
                },
                index,
                undo
            );

        public override void VariableParameterMaintenance()
        {
            int first = FirstAttributes;

            for (int i = first + 1; i < Parameters.InputCount; i++)
                Parameters
                    .Input(i)
                    .ModifyNameAndInfo(
                        ATTRIBUTES + " " + (i - first + 1),
                        "Extra geometry for the matching part branch (merged with the other Attributes ports)."
                    );
        }
    }

    [IoId("b2c4e8a6-3f17-4d92-8a05-1c7b9e0d2a02")]
    public sealed class GeometryComponent : PartsComponent
    {
        public GeometryComponent()
            : base(
                new Nomen(
                    "Geometry",
                    "Prepare parts for nesting (holes auto-detected)",
                    "OpenNest",
                    "Input"
                )
            ) { }

        public GeometryComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("element");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve(
                "Parts",
                "P",
                "Closed part curves. Flat list = each curve a part (holes auto-detected); data tree = one branch per part.",
                Access.Tree
            );
            AddSharedInputs(
                inputs,
                "S",
                true,
                "Extra geometry carried with each part (data-tree: one branch per part; flat list: applied to every part)."
            );
        }

        protected override void Process(IDataAccess access)
        {
            if (!NestGh2Util.Tree(access, 0, out Tree<Curve> tree) || tree.LeafCount == 0)
            {
                access.AddWarning("No parts", "Connect closed part curves.");
                return;
            }

            tree.ToArrays(out Curve[][] branches);
            int leftOut = branches.Sum(b => b.Count(c => c == null || !c.IsClosed));

            if (leftOut > 0)
                access.AddWarning(
                    "Curves left out",
                    leftOut + " curve(s) are empty or not closed and were left out."
                );

            bool list = branches.Length == 1;
            IEnumerable<Curve[]> groups;

            if (list)
                groups = branches[0].Select(c => new[] { c });
            else
                groups = branches;

            SetParts(
                access,
                groups.Select(g => g.Where(c => c != null && c.IsClosed).ToArray()).ToList(),
                tree.Paths.ToList(),
                list
            );
        }
    }
}
