namespace nest_rhino_lib
{
    /// <summary>What the Rhino command writes for a laser, decided without Rhino objects.</summary>
    public static class laser_result
    {
        public const string CUT_LAYER = "opennest_cut", ENGRAVE_LAYER = "opennest_engrave";

        // Curves in a part on the layer of its outline are cut. Everything else in a part is engraved: curves on other layers,
        // texts, hatches, points, labels and folds.
        public static bool is_cut(bool curve, int layer, int outline_layer) { return curve && layer == outline_layer; }
    }
}
