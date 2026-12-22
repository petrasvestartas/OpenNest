# Speed and outline detail

The solvers work with polygons: outlines made of straight segments. A curved edge becomes many short segments, and the more
segments an outline has, the longer the nest takes. Simplifying curved parts therefore saves a lot of time. This page
explains the three settings that control the detail, and what to watch for.

--8<-- "outline_detail.html"

## In short

- Start with the default settings. If the nest is slow and your parts have curved edges, set **Simplify** on Geometry to
  a small positive value.
- Keep that value small compared with the notches and openings that other parts must fit into.
- Use **Hull** only for parts without useful notches.
- You always get your original curves back. The settings change only the outline the solver sees.

## Simplify

**Simplify** is an input of [Geometry](geometry.md), [Geometry (Surfaces)](geometry_srf.md) and
[Geometry (Rhino)](geometry_rhino.md). The value is a length in model units.

| Value | What happens | Speed |
| --- | --- | --- |
| `0` | Every vertex is kept. Curves are sampled very finely. | Slowest for curved parts |
| below 0 | Curves are sampled just as finely; vertices on straight runs are removed. `-1` and `-100` do the same. | Helps parts with many vertices on straight edges, hardly helps curves |
| above 0 | Curves are divided into pieces of about this length, and small details are dropped. | Fast |

The simpler outline is then moved outward a little, and holes inward, until the real part lies inside it. So parts do not
overlap, but the gap between curved edges can be a little larger than you asked for. If a notch only just fits another
part, a large value makes the notch too narrow.

The [Simplify](simplify.md) component does a similar job on curves and shows the number of vertices that remain. It outputs
the simplified curve, so a solver behind it returns that curve and not your original. The figure
above was made with it.

## Hull

The convex hull is the shape of a rubber band around the part. It has fewer vertices, but it closes **every** notch: no other
part can use that space any more. The inside corner of an L-shaped part, for example, is filled in. Holes inside the part are kept.

Use it for discs, rounded plates and other parts without notches. Do not use it for frames, brackets or parts that should
interlock.

## Tolerance

**Tolerance** is an input of [OpenNest1](opennest1.md), which takes curves directly and has no Geometry component in front.
`0` nests the outlines as they are. Above 0, vertices that lie almost on a straight line are dropped. It does not round off
corners or close notches, so it saves much less time than Simplify.

## Which one to use

| Your parts | Setting |
| --- | --- |
| Rectangles and other parts with few straight edges | Default |
| Curved parts, notches not needed | Simplify above 0, or Hull |
| Curved parts that must fit into each other | Simplify above 0, small compared with the notch |
| Very tight fits | Simplify 0, and expect a long solve |
| Long polylines from a scan or an exported file | Simplify above 0 |
