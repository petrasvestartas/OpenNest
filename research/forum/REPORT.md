# What OpenNest users report on the McNeel forum

Read on 2026-12-22: all 235 topics of the [OpenNest category](https://discourse.mcneel.com/c/grasshopper/opennest/131) and
156 others that mention OpenNest. 167 of them describe a problem or a wish. A topic can count in more than one theme.
*People* are the different openers of topics. *Last 3 years* means opened since 2023-12-22. The grouping was done by
hand, so read the counts as an order of size.

State was checked in the code, not in Rhino. "Unreleased" means on a branch, not in 2.96.

| # | Theme | Topics | People | Last 3 years | Last post | State |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | Holes, labels, attributes or transforms do not match the parts | 37 | 35 | 23 | 2026-12-17 | Mostly part order; docs were unclear, now improved |
| 2 | Error from the input geometry | 32 | 32 | 16 | 2026-12-08 | Fixed here, unreleased |
| 3 | Layout not dense, slow, parts left out | 26 | 26 | 13 | 2026-11-04 | Solver work on other branches; left-out parts now reported |
| 4 | Does not run, and no reason is shown | 25 | 22 | 20 | 2026-10-08 | COFF loading and messages fixed here, unreleased |
| 5 | Helper components | 14 | 14 | 7 | 2025-09-28 | Partly fixed |
| 6 | Number of sheets, sheets of different size | 13 | 12 | 9 | 2026-11-24 | Solver bug fixed, unreleased; docs improved |
| 7 | Batches, order, rotation limits | 12 | 11 | 8 | 2026-08-20 | Mostly added since 2.90 or unreleased |
| 8 | Spacing and margin | 9 | 9 | 5 | 2026-08-20 | Spacing of OpenNest1 fixed in 2.94 |
| 9 | Definition broke after an update | 9 | 6 | 9 | 2026-12-08 | One cause fixed here, unreleased |
| 10 | Result disappears or solves again | 6 | 4 | 3 | 2026-08-20 | Fixed up to 2.92 |
| 11 | No open document (Rhino.Compute, Hops, ShapeDiver) | 5 | 5 | 3 | 2026-08-20 | Null document handled here, not tested on a server |

## Themes

**1. Parts do not match.** [225940](https://discourse.mcneel.com/t/225940) [221424](https://discourse.mcneel.com/t/221424) [217350](https://discourse.mcneel.com/t/217350) [217113](https://discourse.mcneel.com/t/217113) [216061](https://discourse.mcneel.com/t/216061) [212093](https://discourse.mcneel.com/t/212093) [209174](https://discourse.mcneel.com/t/209174) [203340](https://discourse.mcneel.com/t/203340) [198413](https://discourse.mcneel.com/t/198413). With a flat list, Geometry looks
for holes and sorts the outlines, so attributes and labels meet the wrong part. Grafting the outlines solves it. This is
how the component works, not a fault, but it was not written down. The output tree that did not match in [209174](https://discourse.mcneel.com/t/209174) was
changed in 2.88 to 2.90.

**2. Input geometry.** [225628](https://discourse.mcneel.com/t/225628) [215804](https://discourse.mcneel.com/t/215804) [210283](https://discourse.mcneel.com/t/210283) [197791](https://discourse.mcneel.com/t/197791) [196038](https://discourse.mcneel.com/t/196038) [188972](https://discourse.mcneel.com/t/188972) [182268](https://discourse.mcneel.com/t/182268) [180449](https://discourse.mcneel.com/t/180449) [210604](https://discourse.mcneel.com/t/210604) [179869](https://discourse.mcneel.com/t/179869). "Object reference not set" or
"Invalid cast" from empty, open or curved items. The most recent one, [225628](https://discourse.mcneel.com/t/225628) (2.96), is another fault: Geometry
(Surfaces) from an older file keeps the old input access. The example file in the docs has it too.

**3. Density and speed.** [224282](https://discourse.mcneel.com/t/224282) [219302](https://discourse.mcneel.com/t/219302) [217697](https://discourse.mcneel.com/t/217697) [207825](https://discourse.mcneel.com/t/207825) [199929](https://discourse.mcneel.com/t/199929) [197632](https://discourse.mcneel.com/t/197632) [199373](https://discourse.mcneel.com/t/199373). Not judged here. In [199373](https://discourse.mcneel.com/t/199373) the convex hull was on;
it is off by default now.

**4. Does not run.** [223173](https://discourse.mcneel.com/t/223173) [220483](https://discourse.mcneel.com/t/220483) [216325](https://discourse.mcneel.com/t/216325) [215881](https://discourse.mcneel.com/t/215881) [210604](https://discourse.mcneel.com/t/210604) [196889](https://discourse.mcneel.com/t/196889) [166450](https://discourse.mcneel.com/t/166450). Loading from memory (COFF) hides the plug-in's folder,
so `nfp_nest` is not found. The reason went only to the command line.

**5. Helpers.** [207438](https://discourse.mcneel.com/t/207438) [160209](https://discourse.mcneel.com/t/160209) (inscribed circle, fixed, unreleased), [108685](https://discourse.mcneel.com/t/108685) [156479](https://discourse.mcneel.com/t/156479) [180449](https://discourse.mcneel.com/t/180449) (unroll, fixed here), [151982](https://discourse.mcneel.com/t/151982) [210283](https://discourse.mcneel.com/t/210283)
(project, now gives a message), [123926](https://discourse.mcneel.com/t/123926) (box packing, new packer, unreleased).

**6. Sheets.** [223887](https://discourse.mcneel.com/t/223887) [221362](https://discourse.mcneel.com/t/221362) [212134](https://discourse.mcneel.com/t/212134) [202961](https://discourse.mcneel.com/t/202961) [194276](https://discourse.mcneel.com/t/194276) [174474](https://discourse.mcneel.com/t/174474) [123926](https://discourse.mcneel.com/t/123926). Copies is 100 when empty, which surprises people. One sheet
only with rectangles was fixed in 2.94. OpenNest1 and OpenNest2 stopped at the first sheet that took no part, with parts
that are not rectangles: fixed, unreleased. No topic asks to have empty sheets in the Sheets output.

**7. Batches, order, rotation.** [220613](https://discourse.mcneel.com/t/220613) [209174](https://discourse.mcneel.com/t/209174) [196694](https://discourse.mcneel.com/t/196694) [192960](https://discourse.mcneel.com/t/192960) [161717](https://discourse.mcneel.com/t/161717) [204353](https://discourse.mcneel.com/t/204353) [205291](https://discourse.mcneel.com/t/205291). Batches came in 2.90. Limits per part and
Input Order are unreleased. No topic reports batches lying on top of each other, a bug found and fixed on `integration`.

**8. Spacing.** [221208](https://discourse.mcneel.com/t/221208) [198953](https://discourse.mcneel.com/t/198953) [192082](https://discourse.mcneel.com/t/192082) [165831](https://discourse.mcneel.com/t/165831). Offset on Geometry counts twice between two parts; the docs say so now.

**9. After an update.** [225628](https://discourse.mcneel.com/t/225628) [219677](https://discourse.mcneel.com/t/219677) [217537](https://discourse.mcneel.com/t/217537) [194276](https://discourse.mcneel.com/t/194276) [186674](https://discourse.mcneel.com/t/186674) [184434](https://discourse.mcneel.com/t/184434).

**10. Results disappear.** [219652](https://discourse.mcneel.com/t/219652) [219677](https://discourse.mcneel.com/t/219677) [216372](https://discourse.mcneel.com/t/216372).

**11. No document.** [136434](https://discourse.mcneel.com/t/136434) [139306](https://discourse.mcneel.com/t/139306) [198512](https://discourse.mcneel.com/t/198512) [213235](https://discourse.mcneel.com/t/213235) [219677](https://discourse.mcneel.com/t/219677).

## Wishes

Guillotine cuts [219677](https://discourse.mcneel.com/t/219677), bars (1D) [207148](https://discourse.mcneel.com/t/207148), best mix of stock sizes [174474](https://discourse.mcneel.com/t/174474), alignment to a pattern [213374](https://discourse.mcneel.com/t/213374), parts of a group close
together [220613](https://discourse.mcneel.com/t/220613).

## Cannot tell

[219727](https://discourse.mcneel.com/t/219727): OpenNest does not load in Rhino 9 WIP. There is no Rhino here to try it.
