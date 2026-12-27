using Rhino.Geometry;

namespace nest_rhino_lib
{
    // Finds which of many flat breps a point lies on. The boxes keep it from measuring the distance
    // to all of them.
    public sealed class brep_lookup
    {
        private readonly Brep[] breps;
        private readonly BoundingBox[] boxes;
        private readonly double tolerance;

        public brep_lookup(Brep[] breps, double tolerance)
        {
            this.breps = breps;
            this.tolerance = tolerance;
            boxes = new BoundingBox[breps.Length];

            for (int i = 0; i < breps.Length; i++)
            {
                boxes[i] = breps[i].GetBoundingBox(true);
                boxes[i].Inflate(2 * tolerance); // more than the test below allows
            }
        }

        // Index of the first brep closer to the point than the tolerance, or -1.
        public int first_at(Point3d point)
        {
            for (int i = 0; i < breps.Length; i++)
                if (
                    boxes[i].Contains(point)
                    && breps[i].ClosestPoint(point).DistanceTo(point) < tolerance
                )
                    return i;

            return -1;
        }
    }
}
