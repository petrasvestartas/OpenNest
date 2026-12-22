# Part-by-part solver (`nest_constructive`)

Profile only: two other branches work on this engine. Measured on the state of `constructive2` on 2026-12-22 (e137bf9),
one thread, with gprof on a static build. Job: 55 parts on several sheets, 6 restarts, about 10 s, valid, 3 sheets.

| Where | Share | Data structure | Verdict |
| --- | ---: | --- | --- |
| `positions()` with everything it calls | 78 % | | |
| - its own loops: every scan row against every edge | 25 % | rows in a `std::set` | replace, patch below |
| - collecting candidates, 6.1 million insertions | 16 % | `std::set` of points | replace, patch below |
| - asking whether to stop, 27 million times | 5 % | | falls away with the patch |
| union and difference of the forbidden regions (Clipper) | 21 % | rebuilt for each part and turn | improve: extend the union |
| stable sorts of the candidates | 15 % | several full sorts in a row | improve: one sort with one key |
| no-fit polygons | 9 % | cache | fine |
| final check of a position | 7 % | | fine, must stay |
| copies of `shared_ptr` | 6 % | | improve: references |

Shares overlap, because the first line contains others.

## Patch ready to apply

The patch is at the end of this file. Each edge visits only the rows it crosses, and candidates are collected in
a vector that is sorted once. It applies to e137bf9 with `patch -p0`, not to the version in `integration`.
CPU seconds, old and new in turn; the placements were equal in all four jobs:

| Job | Runs | Before | After |
| --- | ---: | --- | --- |
| 55 parts, several sheets | 7 | 10.26 (10.12 to 14.48) | 8.04 (7.62 to 12.19) |
| 110 parts, several sheets | 3 | 8.05 (6.68 to 10.02) | 5.42 (5.33 to 8.27) |
| 36 equal parts | 3 | 0.27 (0.26 to 0.27) | 0.22 (0.22 to 0.23) |
| 25 parts with holes | 3 | 1.46 (1.45 to 1.47) | 1.19 (1.18 to 1.19) |

Median and range. In the two large jobs the ranges overlap, since the machine was busy; about a fifth less time is
supported by the two small jobs. Before it goes in it needs more seeds, and a randomised comparison with the old loops.

## Next steps, by expected gain

1. The patch: about 20 %, an hour with the test, low risk.
2. Extend the union of forbidden regions when a part is added instead of building it anew: up to 20 %, one to two days,
   medium risk, because Clipper may return the same region with other vertices and so change layouts.
3. One sort with a combined key: up to 10 %, half a day, low risk if ties keep their order.
4. References instead of `shared_ptr` copies: up to 5 %, an hour, low risk.

## The patch

```diff
--- geometry.orig.cpp	2026-12-22 19:32:02.155762525 +0100
+++ src/nest_constructive_cpp/geometry.cpp	2026-12-22 19:32:02.181770913 +0100
@@ -658,9 +658,9 @@
     if(stopped(stop))return {};
     Paths64 domain{{{left,bottom},{right,bottom},{right,top},{left,top}}};
     Paths64 feasible;
-    std::set<std::pair<I,I>> candidates;
+    std::vector<std::pair<I,I>> candidates; // unsorted, duplicates allowed
     std::vector<std::pair<I,I>> corner_points; // corners_only: unsorted proposals, duplicates allowed
-    auto add=[&](I x,I y){if(x>=left&&x<=right&&y>=bottom&&y<=top){if(corners_only)corner_points.emplace_back(x,y);else candidates.emplace(x,y);}};
+    auto add=[&](I x,I y){if(x>=left&&x<=right&&y>=bottom&&y<=top){if(corners_only)corner_points.emplace_back(x,y);else candidates.emplace_back(x,y);}};
     add(left,bottom);add(right,bottom);add(left,top);add(right,top);
     if(corners_only) {
         // Corners of the free region = vertices of the forbidden region inside the domain and
@@ -681,25 +681,26 @@
     feasible=Difference(domain,forbidden,FillRule::NonZero);
     // Closed-set contacts survive even when feasible polygon area is zero.
     for(const auto* paths:{&feasible,&forbidden})for(const auto& ring:*paths)for(auto v:ring)add(v.x,v.y);
-    std::set<I> rows{bottom,top};
-    for(const auto& ring:feasible)for(auto p:ring)if(p.y>=bottom&&p.y<=top)rows.insert(p.y);
-    for(const auto& ring:forbidden)for(auto p:ring)if(p.y>=bottom&&p.y<=top)rows.insert(p.y);
+    std::vector<I> rows{bottom,top};
+    for(const auto* paths:{&feasible,&forbidden})for(const auto& ring:*paths)for(auto p:ring)if(p.y>=bottom&&p.y<=top)rows.push_back(p.y);
     I step=std::max<I>(1,quantize(std::max(g.config.scan_step,1/g.config.scale),g.config.scale));
     // Bound scan work independently of coordinate scale; critical boundary rows remain included.
     step=std::max<I>(step,(top-bottom)/2048+1);
-    for(I y=bottom;y<top;y+=step)rows.insert(y);
-    size_t visited=0;
-    for(I y:rows) {
+    for(I y=bottom;y<top;y+=step)rows.push_back(y);
+    std::sort(rows.begin(),rows.end());
+    rows.erase(std::unique(rows.begin(),rows.end()),rows.end());
+    if(rows.size()>8192)rows.resize(8192);
+    for(I y:rows){add(left,y);add(right,y);}
+    // Each edge visits only the rows that it crosses.
+    for(const auto* paths:{&feasible,&forbidden})for(const auto& ring:*paths) {
         if(stopped(stop))return {};
-        if(++visited>8192)break;
-        add(left,y);add(right,y);
-        for(const auto* paths:{&feasible,&forbidden})for(const auto& ring:*paths) {
-            if(stopped(stop))return {};
-            for(size_t i=0,j=ring.size()-1;i<ring.size();j=i++) {
-                auto a=ring[j],b=ring[i];
-                if(a.y==b.y) {if(y==a.y){add(a.x,y);add(b.x,y);}continue;}
-                if(y<std::min(a.y,b.y)||y>std::max(a.y,b.y))continue;
-                long double x=a.x+static_cast<long double>(y-a.y)*(b.x-a.x)/(b.y-a.y);
+        for(size_t i=0,j=ring.size()-1;i<ring.size();j=i++) {
+            const auto a=ring[j],b=ring[i];
+            const I low=std::min(a.y,b.y),high=std::max(a.y,b.y);
+            for(auto row=std::lower_bound(rows.begin(),rows.end(),low);row!=rows.end()&&*row<=high;++row) {
+                const I y=*row;
+                if(a.y==b.y){add(a.x,y);add(b.x,y);continue;}
+                const long double x=a.x+static_cast<long double>(y-a.y)*(b.x-a.x)/(b.y-a.y);
                 add(static_cast<I>(std::floor(x)),y);add(static_cast<I>(std::ceil(x)),y);
             }
         }
@@ -785,7 +786,12 @@
         }
     }
     std::vector<std::pair<I,I>> ordered;
-    if(corners_only)ordered=std::move(corner_points);else ordered.assign(candidates.begin(),candidates.end());
+    if(corners_only)ordered=std::move(corner_points);
+    else {
+        std::sort(candidates.begin(),candidates.end());
+        candidates.erase(std::unique(candidates.begin(),candidates.end()),candidates.end());
+        ordered=std::move(candidates);
+    }
     // Bit 2 selects column-major order (nearest column first); the default is row-major.
     const bool column_major=(((direction%8)+8)%8&4)!=0;
     direction=((direction%4)+4)%4;
```
