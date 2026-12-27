using Grasshopper2.UI.Icon;
using Grasshopper2.UI.Icon.Vector;

namespace opennest_gh2
{
    // The icons use the subset of SVG that Grasshopper 2 reads: colours as attributes, no style
    // sheet, no transform. gh:ForegroundStark is black on a light theme and white on a dark one.
    // gh:Foreground would be grey.
    internal static class NestIcon
    {
        // Grasshopper takes the first resource with this text in its name; the folder in front
        // makes it unique.
        public static IIcon Load(string name) =>
            SvgIcon.FromResource(typeof(NestIcon).Assembly, "icons." + name + ".svg");
    }
}
