# Nesting in Rhino (the `OpenNest` command)

OpenNest also runs as a **Rhino command** — no Grasshopper needed. Type **`OpenNest`** on the command line,
select your sheets, select your parts, and it nests them on a background thread (Rhino stays responsive) and
**bakes the result into layers**, carrying each part's markings and Rhino object data along.

It installs with the same package as the Grasshopper components (Rhino **Package Manager** → search **OpenNest**),
on both **Windows and macOS** — one install delivers the Grasshopper components *and* the `OpenNest` command.

**Files to download:**

- [⬇ OpenNest_Rhino.3dm](files/OpenNest_Rhino.3dm) — the example model used below.

---

## How it classifies your selection

You make **one mixed selection** of parts and markup; OpenNest sorts it out automatically by geometry type and
spatial containment — the same logic the Grasshopper *Geometry* components use:

| You draw… | …it becomes |
| --- | --- |
| A **planar surface** (or Brep / NURBS surface / SubD / extrusion) standing on its own | a **part** — its outer loop is the border, its **trimmed inner loops are holes** (kept empty) |
| A **closed solid** that is a flat plate | a **part**, laid flat; equal plates are copies, every thickness gets its own sheets. See [Geometry (Solids)](../components/geometry_solids.md) |
| A **closed curve** standing on its own | a **part** (no holes) |
| **Any closed boundary inside a part** (surface / brep / subd / closed curve) | an **attribute** — kept verbatim and moved *with* its part |
| **Any other geometry inside a part** — text, open curves, hatches, points, dots | an **attribute** — moved with its part |

So **holes come only from trimmed surfaces** (exactly like sheets), and anything sitting inside a part — a logo
outline, an engraving, a label, a drilled feature — rides along as an attribute instead of being nested on its own.

---

## Step by step

### 1 · Prepare the model

Lay out your **parts** (closed polylines or planar surfaces) with their **markings on their own layers**
(here: *Outline*, *Attributes*, *Attributes2*), and place your **sheet surfaces** below. Type `OpenNest`.

![Step 1 — parts with layered markings and two sheet surfaces; type OpenNest](img/step1.png)

### 2 · Select the sheets

At **“Select SHEET(s) to nest onto”**, pick the sheet surface(s) and press **Enter**. A surface's trimmed holes
become keep‑out regions automatically.

![Step 2 — select the two sheet surfaces](img/step2.png)

### 3 · Select the parts and set options

At **“Select PARTS — markup … set options below”**, click the **command‑line options** to configure the nest,
then pick everything (parts **and** their markup) and press **Enter**. Click **`Engine`** to switch between
**NFP**, **Collision** and **Constructive** — the option list changes to that engine's settings.

![Step 3 — select parts + markup with the full option menu](img/step4.png)

### 4 · Read the result

It solves on a background thread (the prompt shows the live progress; **ESC** stops and keeps the best layout so far) and **bakes** into three layers,
with a **sublayer per source layer** (name **and** colour copied) so your layer structure and by‑layer colours
are preserved. If the parts don't fit, extra sheet copies are added to the **right** automatically.

![Step 4 — nested result baked into opennest_outlines / opennest_attributes on two sheets](img/step3.png)

**Output layers**

| Layer | Contents |
| --- | --- |
| `opennest_sheets` | the frame of each used sheet |
| `opennest_outlines` | placed part borders (+ holes), under a sublayer per source layer |
| `opennest_attributes` | placed markings (text, curves, breps…), each keeping its own colour / material / name, under a sublayer per source layer |
| `opennest_rest` | with **Rest** On: what is left of every sheet, to be kept |
| `opennest_labels` | with **Labels** On: name of the part (its Rhino object name) or its number, from 1 in the order picked, as single lines in the part |

Each placed part instance (outline + its attributes) is also put into its own **group**, so you can move a nested
part as a unit.

The command line then shows how full every sheet is, its largest empty rectangle, and cut length and starts, as in
[Nest Report](../components/nest_report.md). Sheets count from 1 there.

---

## Parameters

Pick the engine first; the options below switch to match it. Values are **sticky** for the Rhino session.

**Labels** (Off / On, default Off) is there for every engine: it writes the name or number into each placed part.
Plates out of a model get the same number in the model.
Parts without room for a label are listed in the command line. See [Label](../components/label.md).

**Rest** (Off / On, default Off) draws what is left of every sheet on the layer `opennest_rest`. Pick such a rest as a sheet in the next
job: sheets on this layer are used once and before the others, also with Fit = OneSheet. Delete a rest from the layer once it is cut. See [Offcuts first](../components/offcuts.md).

### Engine = NFP (no‑fit‑polygon + genetic algorithm)

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 8 | Orientation angles each part may try (360/n). More = tighter, slower. The solver also tries angles that line up a part's longest edge, so 1 does not keep parts as drawn. The command has no limit per part; for a fixed grain direction use the Grasshopper component [Geometry](../components/geometry.md). |
| **Placement** | Gravity | How parts are pulled together. Box: smallest bounding rectangle. Gravity: compact towards one side. Squeeze: smallest convex hull. BottomLeft: every part as far left as possible, then as low as possible. |
| **Spacing** | 0 | Gap kept between placed parts and from the sheet edge (model units). |
| **Seed** | 30 | Random seed (same seed = same result). |
| **Iterations** | 10 | GA generations to evolve — the result tightens each generation. |
| **Mutation** | 10 | GA mutation rate. |
| **Population** | 10 | GA population size. |
| **AllRotations** | Yes | Try every orientation per placement for the tightest pack (capped at 8). |
| **InputOrder** | Off | Off / Loose / Strict: whether the parts keep the order in which you picked them. See [Nest in a given order](../components/fixed_order.md). |
| **ElementHoles** | Fill | Nest smaller parts **into** larger parts' holes (Off / Fill). |

### Engine = Collision (penetration‑depth physics relaxation)

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 3600 | Number of start angles; parts end at any angle. 1 = parts are not turned. |
| **Seed** | 100 | Random seed; change it if a run spills to a second sheet. |
| **Starts** | 1 | Multi‑start: run this many seeds and keep the densest. |
| **Iterations** | 4000 | Relaxation rounds; higher packs tighter but is slower. |
| **Poles** | 48 | Inscribed circles per part for collision tests; more = cleaner pack, slower. |
| **ElementHoles** | Fill | Nest small parts into larger parts' holes (Off / Fill / FillFirst). |
| **Compact** | BottomLeft | Post‑pack tightening slide (Off / BottomLeft / Multi). |
| **Fit** | OneSheet | OneSheet = fill a single sheet (overflow placed outside); AllParts = use as many sheets as needed. |

### Engine = Constructive (part by part)

| Option | Default | Description |
| --- | --- | --- |
| **Rotations** | 8 | Even steps of 360/n degrees each part may turn. 1 = parts are not turned. |
| **ExtraAngles** | Yes | Also line up parts drawn tilted, and tilt a part that fits the sheet in no other way. |
| **Spacing** | 0 | Gap kept between placed parts and from the sheet edge (model units). The same value as for NFP. |
| **Seed** | 100 | Another number gives another layout. |
| **Seconds** | 10 | Time the solver may use; it uses all of it. |
| **LayoutSearch** | Yes | Improve the best layout for most of the time. No: only build new layouts. |
| **InputOrder** | Off | Off / Loose / Strict: whether the parts keep the order in which you picked them. See [Nest in a given order](../components/fixed_order.md). |
| **Threads** | 2 | Processor threads that search at the same time. |
| **ElementHoles** | Fill | Nest smaller parts into larger parts' holes (Off / Fill). |
| **Mirror** | No | Yes: parts may also be turned over. Only for material with two equal sides. |

<figure class="shot" markdown>
[![47 parts, some with holes, nested on two sheets by the OpenNest command](img/constructive.webp)](img/constructive.webp){ target=_blank }
<figcaption markdown>47 surfaces nested by the command with **Engine** Constructive, **Spacing** 5 and **Seconds** 5.</figcaption>
</figure>

!!! tip "Which engine?"
    **NFP** packs with exact no‑fit‑polygon math — best for clean, non‑overlapping layouts of polygonal parts.
    **Collision** uses an inscribed‑circle (Poles) surrogate that relaxes overlaps — great for dense packing, but
    very sharp corners can need more **Poles**. For guaranteed no‑overlap on spiky shapes, use **NFP**.
    **Constructive** is for equal rectangular sheets and a fixed time. More in [Which solver?](../components/which_solver.md).

---

## Notes

- Every vertex of a boundary is kept (no simplification) and curved edges are divided finely, so placed parts never overlap their neighbours.
- The solve runs on a background thread and keeps Rhino responsive (you can orbit/zoom while it works); the
  command line shows live progress.
- Results are baked as real Rhino geometry (not a live preview), wrapped in a single **Undo** — so one `Undo`
  removes the whole nest.
