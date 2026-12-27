using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.Parameters.Standard;
using opennest_2;

namespace opennest_gh2.components
{
    // Input Order: a text input with the three words to pick from. Grasshopper turns a wired number
    // or Boolean into text, but not a word into a number. Older files bring their own Boolean or
    // integer input.
    internal static class PartOrderInput
    {
        public static IParameter Make(string info)
        {
            TextParameter input = new TextParameter("Input Order", "Input Order", info, Access.Item)
            {
                Requirement = Requirement.MayBeMissing,
            };

            foreach (string name in PartOrders.Names)
                input.Presets.Add(name, name, name);

            input.Set(PartOrders.Names[0]);

            return input;
        }

        public static PartOrder Read(IDataAccess access, int input)
        {
            if (!access.GetIPear(input, out IPear pear) || pear?.Item == null)
                return PartOrder.Off;

            if (PartOrders.TryRead(pear.Item, out PartOrder order))
                return order;

            access.AddWarning(
                "Input Order",
                pear.Item + " is not Off, Loose or Strict. Off is used."
            );

            return PartOrder.Off;
        }
    }
}
