using Grasshopper2.UI.Icon;

namespace opennest_gh2
{
    internal static class NestIcon
    {
        public static IIcon Load(string name) => icons.SvgVectorIcon.Load(name + ".svg");
    }
}
