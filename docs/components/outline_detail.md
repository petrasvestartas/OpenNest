# Speed and outline detail

Curves become short straight pieces, and many pieces make a nest slow. **Simplify** is the setting that helps.

--8<-- "outline_detail.html"

You always get your original curves back.

## Simplify

An input of [Geometry](geometry.md), [Geometry (Surfaces)](geometry_srf.md) and [Geometry (Rhino)](geometry_rhino.md), in model units.

| Value | Effect | Speed |
| --- | --- | --- |
| `0` | Every vertex is kept | Slowest |
| below 0 | Only vertices on straight runs are removed; `-1` and `-100` do the same | Little faster for curves |
| above 0 | Curves in pieces of about this length | Fast |

The simpler outline always contains the part: no overlap, but slightly larger gaps. A large value closes narrow notches.

## Hull

The convex hull closes **every** notch; holes stay. Good for discs and rounded plates, not for frames, brackets or parts that interlock.

## Which one to use

| Your parts | Setting |
| --- | --- |
| Straight edges | Default |
| Curved, notches not needed | Simplify above 0, or Hull |
| Curved, fitting into each other | Simplify above 0, small compared with the notch |
| Very tight fits | Simplify 0, slow |
| Scans, long polylines | Simplify above 0 |

??? note "OpenNest1, and the Simplify component"

    [OpenNest1](opennest1.md) has **Tolerance** instead: above 0, vertices almost on a straight line are dropped. It saves less time than Simplify.

    The [Simplify](simplify.md) component shows how many vertices remain, but the solver then returns the simpler curve.
