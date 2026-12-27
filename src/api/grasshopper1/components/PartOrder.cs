using System;
using System.Globalization;
using GH_IO.Serialization;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Parameters;
using Grasshopper.Kernel.Types;

namespace opennest_2
{
    // Names and texts of PartOrder (nest_lib/OpenNestCore/Nesting.cs), the same for all interfaces.
    public static class PartOrders
    {
        public static readonly string[] Names = { "Off", "Loose", "Strict" };

        public const string Info =
            "Order of the parts.\n"
            + "Off (default): the solver chooses the order.\n"
            + "Loose: parts are placed in the order they are supplied. A later part may still fill a gap on an earlier sheet.\n"
            + "Strict: a part that does not fit on the current sheet goes to the next sheet, and no later part goes back. Usually needs the most sheets.\n"
            + "A part that fits on no sheet is left out.";

        // Files and wires of older versions say True / False, On / Off or 1 / 0.
        public static bool TryParse(string text, out PartOrder order)
        {
            order = PartOrder.Off;

            switch ((text ?? "").Trim().ToLowerInvariant())
            {
                case "off":
                case "false":
                case "no":
                case "0":
                    return true;
                case "loose":
                case "on":
                case "true":
                case "yes":
                case "1":
                    order = PartOrder.Loose;
                    return true;
                case "strict":
                case "2":
                    order = PartOrder.Strict;
                    return true;
                default:
                    if (
                        !double.TryParse(
                            text,
                            NumberStyles.Float,
                            CultureInfo.InvariantCulture,
                            out double number
                        )
                    )
                        return false;

                    order = FromNumber(number);

                    return true;
            }
        }

        // Every other number counts as Loose: it was True before there were three choices.
        public static PartOrder FromNumber(double number) =>
            number == 0 ? PartOrder.Off
            : number == 2 ? PartOrder.Strict
            : PartOrder.Loose;

        // What an input gives: a Boolean, a number or a word.
        public static bool TryRead(object value, out PartOrder order)
        {
            order = PartOrder.Off;

            switch (value)
            {
                case bool on:
                    order = on ? PartOrder.Loose : PartOrder.Off;
                    return true;
                case int number:
                    order = FromNumber(number);
                    return true;
                case double number:
                    order = FromNumber(number);
                    return true;
                case string text:
                    return TryParse(text, out order);
                default:
                    return false;
            }
        }
    }

    // The Grasshopper 1 input: an integer with three named values that also takes a Boolean or a
    // word, and reads the Boolean stored by older files. Not public, so that Grasshopper does not
    // list it as a parameter of its own.
    internal sealed class PartOrderParam : Param_Integer
    {
        public PartOrderParam(string name)
        {
            Name = NickName = name;
            Description = PartOrders.Info;
            Access = GH_ParamAccess.item;
            Optional = true;

            for (int i = 0; i < PartOrders.Names.Length; i++)
                AddNamedValue(PartOrders.Names[i], i);

            SetPersistentData(0);
        }

        protected override GH_Integer PreferredCast(object data)
        {
            object value;

            if (data is IGH_Goo goo)
                value = goo.ScriptVariable();
            else
                value = data;

            if (PartOrders.TryRead(value, out PartOrder order))
                return new GH_Integer((int)order);

            return base.PreferredCast(data);
        }

        // The stored Boolean gets the number beside it that an integer input looks for. Without it
        // Grasshopper reports the file as damaged and the input is empty.
        public override bool Read(GH_IReader reader)
        {
            GH_IReader item = reader
                .FindChunk("PersistentData")
                ?.FindChunk("Branch", 0)
                ?.FindChunk("Item", 0);

            if (item != null && item.ItemExists("boolean") && !item.ItemExists("number"))
                (item as GH_IWriter)?.SetInt32("number", item.GetBoolean("boolean") ? 1 : 0);

            return base.Read(reader);
        }
    }
}
