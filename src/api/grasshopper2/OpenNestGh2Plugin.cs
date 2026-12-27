using System.Runtime.InteropServices;
using Grasshopper2.Framework;
using Grasshopper2.UI.Icon;
using Rhino.PlugIns;

// Grasshopper 2 reads the identity of a plug-in from the assembly: the id from this Guid, the name,
// description, version and copyright from the project file.
[assembly: Guid("a1f0c3e2-7b54-4d96-9e21-6c8b0f3a4d50")]
[assembly: PlugInDescription(DescriptionType.Organization, "Petras Vestartas")]
[assembly: PlugInDescription(DescriptionType.Email, "petrasvestartas@gmail.com")]
[assembly: PlugInDescription(
    DescriptionType.WebSite,
    "https://petrasvestartas.github.io/OpenNest/"
)]

namespace opennest_gh2
{
    public sealed class OpenNestGh2Plugin : Plugin
    {
        public override IIcon Icon => NestIcon.Load("opennest");
        public override string LicenceDescription => "MIT";
    }

    // Rhino wants one of these in every .rhp file.
    [Guid("c1d2e3f4-5a6b-4c7d-8e9f-0a1b2c3d4e5f")]
    public sealed class OpenNestGh2RhinoPlugin : PlugIn { }
}
