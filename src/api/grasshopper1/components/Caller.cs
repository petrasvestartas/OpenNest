using Grasshopper.Kernel;

namespace opennest_2
{
    internal static class Caller
    {
        /// <summary>True when code computes the component by itself: without a document, or in a
        /// document that is switched off, as Rhino's own functions for components do. Such a
        /// document runs no solution, so nothing would ask again for the result of a background
        /// solve. A document that solves, on the canvas, in the player or inside a cluster, is
        /// switched on.</summary>
        public static bool Alone(IGH_DocumentObject component)
        {
            GH_Document document = component.OnPingDocument();
            return document == null
                || (!document.Enabled && document.SolutionState != GH_ProcessStep.Process);
        }
    }
}
