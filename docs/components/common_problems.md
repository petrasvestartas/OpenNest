# Common problems

What users ask about most, and what to do.

## The solver gives no result

Since release 2.97 the solvers show the reason as an error on the component. In older releases it is only written to the
Rhino command line.

1. **Is Run on?** With Run off, the output is empty.
2. **Is OpenNest loaded from memory?** Type `GrasshopperDeveloperSettings` in Rhino, untick *Memory load \*.GHA assemblies
   using COFF byte arrays* and restart Rhino. With the box ticked, releases up to 2.96 do not find their solver
   library (`Unable to load DLL 'nfp_nest'`). Later releases do in Rhino 8 with .NET; on .NET Framework the box must stay
   unticked.
3. **Did you copy the files by hand?** The libraries `nfp_nest`, `nest_physics` and `nest_constructive` must be next to
   `opennest_2.gha`, and Windows must not block them (file properties, *Unblock*). The Package Manager does both.

## Attributes, holes or labels go to the wrong part

The parts are not in the order you expect. With a **flat list** of outlines, Geometry looks for holes and sorts the
outlines, so part 0 may not be your curve 0.

- **Graft** the outlines, or put every outline and its holes in one branch. The order then stays yours.
- Give Attributes the same branches: branch i belongs to part i.
- The Borders output of Geometry shows the outlines in the order the solver uses.
- To move your own geometry, use the **Transforms** output with the same branches. Copies of one part have one
  transform each.

## Parts stay outside the sheets

A part with **Sheet Id** `-1` did not fit. Since release 2.97 the solvers also warn how many there are.

- Raise **Copies** on [Sheets](sheets.md): it is the *total* number of sheets.
- **The part is longer than the sheet, but fits at an angle.** Leave **Rotations** on Geometry empty (Grasshopper 1) or 0
  (Grasshopper 2). A number there is a limit, and 1 or 4 allows no such angle. See
  [Parts longer than the sheet](long_parts.md), with an example file.
- In OpenNestCollision, the option **Fit** may be set to *One sheet (max fill)*. It fills one sheet and leaves the rest out,
  whatever **Copies** says. Choose *All parts*.
- Lower the offsets. The gap between parts is **twice** the Offset on Geometry.
- With sheets of different sizes and parts that are not rectangles, OpenNest1 and OpenNest2 stop at the first sheet on
  which nothing fits. Put the largest sheets first, or use [OpenNestCollision](opennest_collision.md).

## Too many sheets

**Copies** on Sheets is 100 when nothing is connected. Connect the number of sheets you have.

## "Object reference not set to an instance of an object"

Up to release 2.96 an empty, invalid or open curve could stop Sheets and Geometry with this message. Remove such items
(*Clean Tree*, *Closed*), or update: later releases leave them out and name them in a warning.

## "GetDataTree() can only be called on a parameter with access set to GH_ParamAccess.tree"

Geometry (Surfaces) shows this in definitions saved with an older release. Place a new component and connect it again, or
update to release 2.97 or later.

## It is slow

See [Speed and outline detail](outline_detail.md). Parts with thousands of vertices are the usual reason.
