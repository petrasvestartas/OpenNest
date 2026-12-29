// Port of MIConvexHull (C#) for three dimensions. Its licence:
//
// The MIT License (MIT)
//
// MIConvexHull, Copyright (c) 2015 David Sehnal, Matthew Campbell
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#include "quick_hull3.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>

namespace on_core {
namespace {

constexpr int DIM = 3;
constexpr unsigned CONNECTOR_TABLE_SIZE = 2017;
constexpr double INF = std::numeric_limits<double>::infinity();

using Buffer = std::vector<int>;

/// A triangle of the hull with its neighbours and the points above it.
struct Face {
    int index = 0;
    std::array<int, DIM> adjacent{};
    std::array<int, DIM> vertices{};
    std::array<double, DIM> normal{};
    double offset = 0.0;
    int furthest = 0;
    bool in_list = false;
    bool flipped = false;
    Face* next = nullptr;
    Face* previous = nullptr;
    Buffer* beyond = nullptr;
};

/// Faces that still have points beyond them. The face with the most points tends to be first.
class FaceList {
public:
    Face* first = nullptr;

    /// Adds a face; the one with the most points above it comes first.
    void add(Face* f) {
        if (f->in_list) {
            if (first->beyond->size() < f->beyond->size()) {
                remove(f);
                add_first(f);
            }
        } else if (first && first->beyond->size() < f->beyond->size()) {
            add_first(f);
        } else {
            f->in_list = true;

            if (last_)
                last_->next = f;

            f->previous = last_;
            last_ = f;

            if (!first)
                first = f;
        }
    }

    void remove(Face* f) {
        if (!f->in_list)
            return;

        f->in_list = false;
        (f->previous ? f->previous->next : first) = f->next;
        (f->next ? f->next->previous : last_) = f->previous;
        f->next = f->previous = nullptr;
    }

private:
    Face* last_ = nullptr;

    void add_first(Face* f) {
        f->in_list = true;
        first->previous = f;
        f->next = first;
        first = f;
    }
};

/// Convex hull in space.
class QuickHull {
public:
    QuickHull(int n, const double* xyz, double tolerance)
        : n_(n),
          tol_(tolerance),
          pos_(xyz, xyz + 3 * n),
          visited_(n, 0),
          table_(CONNECTOR_TABLE_SIZE) {
        empty_ = new_buffer();
        beyond_ = new_buffer();
    }

    /// Adds points until all lie inside, then writes the hull.
    void run(Hull3& out) {
        find_extremes();
        shift_positions();
        create_simplex();

        // Every round deals with one point for good, so this many rounds mean noise broke the
        // bookkeeping.
        for (long long rounds = 0; unprocessed_.first; rounds++) {
            if (rounds > 10LL * n_)
                throw std::out_of_range("no progress");

            Face* f = unprocessed_.first;
            current_ = f->furthest;
            add_to_center(current_);
            tag_affected(f->index);

            if (!singular_.count(current_) && create_cone())
                commit_cone();
            else
                handle_singular();

            for (int i : affected_)
                tagged_[i] = 0;
        }

        collect(out);
    }

private:
    /// A new face between the new point and an edge of the horizon.
    struct ConeFace {
        Face* face;
        int pivot_index;
        Face* pivot;
        int pivot_adjacent;
        Face* old_face;
    };

    /// An open edge of a new face, waiting for its neighbour.
    struct Connector {
        Face* face;
        int edge;
        unsigned hash;
        int a;
        int b;
    };

    int n_;
    double tol_;
    std::vector<double> pos_;
    std::vector<char> visited_;
    std::vector<std::vector<Connector>> table_;

    /// Buffers change owner by pointer. The shared empty buffer can end up being filled that way;
    /// the original does the same.
    std::vector<std::unique_ptr<Buffer>> buffers_;
    std::vector<Buffer*> free_buffers_;
    Buffer* empty_;
    Buffer* beyond_;

    std::vector<std::unique_ptr<Face>> faces_;
    std::vector<char> tagged_;
    Buffer free_faces_;
    Buffer hull_;
    Buffer affected_;
    Buffer stack_;
    std::vector<ConeFace> cone_;
    std::set<int> singular_;
    FaceList unprocessed_;

    std::array<std::vector<int>, DIM> extremes_;
    std::array<double, DIM> min_{};
    std::array<double, DIM> max_{};
    std::array<double, DIM> center_{};
    int narrow_dim_ = 0;
    int center_count_ = 0;
    int current_ = 0;
    int furthest_ = 0;
    double max_distance_ = 0.0;

    double at(int v, int d) const {
        return pos_[DIM * v + d];
    }

    Buffer* new_buffer() {
        buffers_.push_back(std::make_unique<Buffer>());
        return buffers_.back().get();
    }

    void recycle(Buffer* b) {
        b->clear();
        free_buffers_.push_back(b);
    }

    /// A face from the list of free ones, or a new one.
    Face* new_face() {
        if (!free_faces_.empty()) {
            const int i = free_faces_.back();
            free_faces_.pop_back();

            return faces_[i].get();
        }

        auto f = std::make_unique<Face>();
        f->index = static_cast<int>(faces_.size());

        if (free_buffers_.empty())
            f->beyond = new_buffer();
        else {
            f->beyond = free_buffers_.back();
            free_buffers_.pop_back();
        }

        faces_.push_back(std::move(f));
        tagged_.push_back(0);

        return faces_.back().get();
    }

    /// Indices of the lowest and highest points per axis, lowest first. at() throws on broken
    /// adjacency.
    void find_extremes() {
        size_t fewest = std::numeric_limits<size_t>::max();

        for (int d = 0; d < DIM; d++) {
            std::vector<int> lowest;
            std::vector<int> highest;
            double lo = INF;
            double hi = -INF;

            for (int j = 0; j < n_; j++) {
                const double v = at(j, d);
                double diff = lo - v;

                if (diff >= tol_) {
                    lo = v;
                    lowest.assign(1, j);
                } else if (diff > 0) {
                    lo = v;
                    drop(lowest, d, lo);
                    lowest.push_back(j);
                } else if (diff > -tol_) {
                    lowest.push_back(j);
                }

                diff = v - hi;

                if (diff >= tol_) {
                    hi = v;
                    highest.assign(1, j);
                } else if (diff > 0) {
                    hi = v;
                    drop(highest, d, lo); // the original compares with the minimum here too
                    highest.push_back(j);
                } else if (diff > -tol_) {
                    highest.push_back(j);
                }
            }

            min_[d] = lo;
            max_[d] = hi;
            lowest.insert(lowest.end(), highest.begin(), highest.end());

            if (lowest.size() < fewest) {
                fewest = lowest.size();
                narrow_dim_ = d;
            }

            extremes_[d] = std::move(lowest);
        }
    }

    /// Drops the points that lie below lo in direction d.
    void drop(std::vector<int>& list, int d, double lo) const {
        list.erase(
            std::remove_if(
                list.begin(), list.end(),
                [&](int i) {
                    return lo - at(i, d) > tol_;
                }
            ),
            list.end()
        );
    }

    /// Moves the points away from the origin, so that the largest coordinate is twice the smallest.
    void shift_positions() {
        std::array<double, DIM> shift{};

        for (int d = 0; d < DIM; d++)
            shift[d] = max_[d] == min_[d] ? 0.0 : (max_[d] - min_[d]) - min_[d];

        for (size_t i = 0; i < pos_.size(); i++)
            pos_[i] += shift[i % DIM];
    }

    std::array<double, DIM> between(int to, int from) const {
        return {at(to, 0) - at(from, 0), at(to, 1) - at(from, 1), at(to, 2) - at(from, 2)};
    }

    /// Volume spanned by the edges 0..last; the missing ones are filled with small numbers.
    static double simplex_volume(
        const std::array<std::array<double, DIM>, DIM>& edges, int last, double big
    ) {
        double m[9];

        for (int i = 0; i < 9; i++)
            m[i] = i / 3 <= last ? edges[i / 3][i % 3] : ((i % 2 ? -1.0 : 1.0) * i) / big;

        return std::abs(
            m[0] * m[4] * m[8] + m[1] * m[5] * m[6] + m[2] * m[3] * m[7] - m[0] * m[5] * m[7] -
            m[1] * m[3] * m[8] - m[2] * m[4] * m[6]
        );
    }

    /// Adds the candidates that make the largest simplex until there are four points or no volume
    /// is left.
    void grow_simplex(
        std::vector<int>& points,
        std::array<std::array<double, DIM>, DIM>& edges,
        int& index,
        std::vector<int> candidates,
        double min_volume,
        double big
    ) {
        while (index < DIM && !candidates.empty()) {
            int best = -1;
            std::array<double, DIM> best_edge{};
            double best_volume = min_volume;

            for (int i = static_cast<int>(candidates.size()) - 1; i >= 0; i--) {
                const int v = candidates[i];

                if (std::find(points.begin(), points.end(), v) != points.end()) {
                    candidates.erase(candidates.begin() + i);
                    continue;
                }

                edges[index] = between(v, points[0]);
                const double volume = simplex_volume(edges, index, big);

                if (best_volume < volume) {
                    best_volume = volume;
                    best = v;
                    best_edge = edges[index];
                }
            }

            if (best == -1)
                return;

            candidates.erase(std::find(candidates.begin(), candidates.end(), best));
            points.push_back(best);
            edges[index++] = best_edge;
            add_to_center(best);
        }
    }

    /// Four points that span as much space as possible.
    std::vector<int> initial_points() {
        const double big = (max_[0] + max_[1] + max_[2]) * DIM * n_;
        std::vector<int>& narrow = extremes_[narrow_dim_];
        std::vector<int> points{narrow.at(0), narrow.back()};
        narrow.erase(narrow.begin());

        if (!narrow.empty())
            narrow.pop_back();

        visited_[points[0]] = visited_[points[1]] = 1;
        add_to_center(points[0]);
        add_to_center(points[1]);

        std::array<std::array<double, DIM>, DIM> edges{};
        edges[0] = between(points[1], points[0]);
        int index = 1;
        std::vector<int> candidates;

        for (const std::vector<int>& e : extremes_)
            candidates.insert(candidates.end(), e.begin(), e.end());

        grow_simplex(
            points,
            edges,
            index,
            candidates,
            1e-10,
            big
        );

        if (points.size() <= DIM) {
            candidates.resize(n_);

            for (int i = 0; i < n_; i++)
                candidates[i] = i;

            grow_simplex(
                points,
                edges,
                index,
                candidates,
                0.0,
                big
            );
        }

        return points;
    }

    /// Builds the first tetrahedron and gives every point to a face it lies above.
    void create_simplex() {
        const std::vector<int> points = initial_points();
        std::array<Face*, DIM + 1> simplex{};

        for (int i = 0; i <= DIM; i++) {
            Face* f = new_face();

            for (int j = 0, k = 0; j <= DIM; j++)
                if (i != j)
                    f->vertices[k++] = points.at(j); // throws for flat input

            std::sort(f->vertices.begin(), f->vertices.end());
            face_plane(*f);
            simplex[i] = f;
        }

        for (int i = 0; i < DIM; i++)
            for (int j = i + 1; j <= DIM; j++)
                connect_simplex(*simplex[i], *simplex[j]);

        for (Face* f : simplex) {
            max_distance_ = -INF;
            furthest_ = 0;

            for (int i = 0; i < n_; i++)
                if (!visited_[i])
                    test_beyond(*f, *f->beyond, i);

            f->furthest = furthest_;

            if (f->beyond->empty())
                hull_.push_back(f->index);
            else
                unprocessed_.add(f);
        }

        for (int v : points)
            visited_[v] = 0;
    }

    /// Links two faces that share an edge.
    void connect_simplex(Face& l, Face& r) {
        for (int v : l.vertices)
            visited_[v] = 0;

        for (int v : r.vertices)
            visited_[v] = 1;

        int i = 0;

        while (i < DIM && visited_[l.vertices[i]])
            i++;

        if (i == DIM)
            return;

        for (int j = i + 1; j < DIM; j++)
            if (!visited_[l.vertices[j]])
                return;

        l.adjacent[i] = r.index;

        for (int v : l.vertices)
            visited_[v] = 0;

        for (i = 0; i < DIM && !visited_[r.vertices[i]]; i++) {
        }

        r.adjacent.at(i) = l.index;
    }

    /// Plane of a face, pointing away from the centre. False when the face has no area.
    bool face_plane(Face& f) const {
        const std::array<double, DIM> x = between(f.vertices[1], f.vertices[0]);
        const std::array<double, DIM> y = between(f.vertices[2], f.vertices[1]);
        const double nx = x[1] * y[2] - x[2] * y[1];
        const double ny = x[2] * y[0] - x[0] * y[2];
        const double nz = x[0] * y[1] - x[1] * y[0];
        const double scale = 1.0 / std::sqrt(nx * nx + ny * ny + nz * nz);
        f.normal = {scale * nx, scale * ny, scale * nz};

        if (std::isnan(f.normal[0]))
            return false;

        double offset = 0.0;
        double center_distance = 0.0;

        for (int d = 0; d < DIM; d++) {
            offset += f.normal[d] * at(f.vertices[0], d);
            center_distance += f.normal[d] * center_[d];
        }

        f.offset = -offset;
        center_distance -= offset;
        f.flipped = center_distance > 0;

        if (f.flipped) {
            for (double& v : f.normal)
                v = -v;

            f.offset = offset;
        }

        return true;
    }

    double distance(int v, const Face& f) const {
        double d = f.offset;

        for (int i = 0; i < DIM; i++)
            d += f.normal[i] * at(v, i);

        return d;
    }

    /// Notes a point that lies above a face, and the furthest of them.
    void test_beyond(const Face& f, Buffer& beyond, int v) {
        const double d = distance(v, f);

        if (!(d >= tol_))
            return;

        // Among points at practically the same distance the highest in x, y, z order wins.
        if (d > max_distance_ && (!(d - max_distance_ < tol_) || lexically_after(v, furthest_))) {
            max_distance_ = d;
            furthest_ = v;
        }

        beyond.push_back(v);
    }

    bool lexically_after(int u, int v) const {
        for (int d = 0; d < DIM; d++)
            if (at(u, d) != at(v, d))
                return at(u, d) > at(v, d);

        return false;
    }

    /// Points beyond f among those that were beyond the faces it replaces. b may be null.
    void find_beyond(Face& f, const Buffer& a, const Buffer* b) {
        Buffer& found = *beyond_;
        max_distance_ = -INF;
        furthest_ = 0;

        if (b) {
            for (size_t i = 0; i < b->size(); i++)
                visited_[(*b)[i]] = 1;

            visited_[current_] = 0;
        }

        for (size_t i = 0; i < a.size(); i++) {
            const int v = a[i];

            if (v == current_)
                continue;

            if (b)
                visited_[v] = 0;

            test_beyond(f, found, v);
        }

        if (b)
            for (size_t i = 0; i < b->size(); i++)
                if (visited_[(*b)[i]])
                    test_beyond(f, found, (*b)[i]);

        f.furthest = furthest_;
        Buffer* old = f.beyond;
        f.beyond = &found;
        old->clear();
        beyond_ = old;
    }

    /// Finds the faces the point can see.
    void tag_affected(int start) {
        affected_.assign(1, start);
        stack_.assign(1, start);
        tagged_[start] = 1;

        while (!stack_.empty()) {
            const Face& top = *faces_[stack_.back()];
            stack_.pop_back();

            for (int a : top.adjacent) {
                if (tagged_.at(a) || !(distance(current_, *faces_[a]) >= tol_))
                    continue;

                affected_.push_back(a);
                tagged_[a] = 1;
                stack_.push_back(a);
            }
        }
    }

    /// One new face from the current point to every edge between affected and unaffected faces.
    bool create_cone() {
        cone_.clear();

        for (int old_index : affected_) {
            Face* old_face = faces_[old_index].get();

            for (int side = 0; side < DIM; side++) {
                const int a = old_face->adjacent[side];

                if (tagged_.at(a))
                    continue;

                Face* adjacent = faces_[a].get();
                int back = 0;

                for (int j = 0; j < DIM; j++)
                    if (adjacent->adjacent[j] == old_index) {
                        back = j;
                        break;
                    }

                Face* f = new_face();
                f->vertices = old_face->vertices;
                std::array<int, DIM>& v = f->vertices;
                // Replace the vertex opposite the shared edge and keep the three sorted.
                int slot;

                if (current_ < v[side]) {
                    for (slot = side; slot > 0 && v[slot - 1] > current_; slot--)
                        v[slot] = v[slot - 1];
                } else {
                    for (slot = side; slot < DIM - 1 && v[slot + 1] < current_; slot++)
                        v[slot] = v[slot + 1];
                }

                v[slot] = current_;

                if (!face_plane(*f))
                    return false;

                cone_.push_back(
                    {f,
                        slot,
                        adjacent,
                        back,
                        old_face}
                );
            }
        }

        return true;
    }

    /// Links the new faces to the hull.
    void commit_cone() {
        for (const ConeFace& c : cone_) {
            Face* f = c.face;
            f->adjacent[c.pivot_index] = c.pivot->index;
            c.pivot->adjacent[c.pivot_adjacent] = f->index;

            for (int j = 0; j < DIM; j++)
                if (j != c.pivot_index)
                    connect(f, j);

            const Buffer& pivot = *c.pivot->beyond;
            const Buffer& old = *c.old_face->beyond;

            if (pivot.empty())
                find_beyond(*f, old, nullptr);
            else if (pivot.size() < old.size())
                find_beyond(*f, pivot, &old);
            else
                find_beyond(*f, old, &pivot);

            if (f->beyond->empty()) {
                hull_.push_back(f->index);
                unprocessed_.remove(f);
                recycle(f->beyond);
                f->beyond = empty_;
            } else {
                unprocessed_.add(f);
            }
        }

        for (int i : affected_) {
            Face* f = faces_[i].get();
            unprocessed_.remove(f);
            f->adjacent.fill(-1);
            free_faces_.push_back(i);
        }
    }

    /// Pairs up new faces that share the edge opposite vertex `edge`.
    void connect(Face* f, int edge) {
        const int a = f->vertices[edge == 0 ? 1 : 0];
        const int b = f->vertices[edge == 2 ? 1 : 2];
        unsigned hash = 23;
        hash += 31 * hash + static_cast<unsigned>(a);
        hash += 31 * hash + static_cast<unsigned>(b);
        auto& list = table_[hash % CONNECTOR_TABLE_SIZE];

        for (size_t i = 0; i < list.size(); i++) {
            const Connector c = list[i];

            if (c.hash != hash || c.a != a || c.b != b)
                continue;

            list.erase(list.begin() + i);
            c.face->adjacent[c.edge] = f->index;
            f->adjacent[edge] = c.face->index;

            return;
        }

        list.push_back(
            {f,
                edge,
                hash,
                a,
                b}
        );
    }

    /// The current point makes a face without area: leave it and all points around it out of the
    /// hull.
    void handle_singular() {
        remove_from_center(current_);
        singular_.insert(current_);

        for (int i : affected_) {
            Face* f = faces_[i].get();
            singular_.insert(f->beyond->begin(), f->beyond->end());
            hull_.push_back(i);
            unprocessed_.remove(f);
            recycle(f->beyond);
            f->beyond = empty_;
        }
    }

    void add_to_center(int v) {
        for (double& c : center_)
            c *= center_count_;

        const double f = 1.0 / ++center_count_;

        for (int d = 0; d < DIM; d++)
            center_[d] = f * (center_[d] + at(v, d));
    }

    /// Takes a point out of the middle of the hull.
    void remove_from_center(int v) {
        for (double& c : center_)
            c *= center_count_;

        double f;

        if (--center_count_ > 0)
            f = 1.0 / center_count_;
        else
            f = 0.0;

        for (int d = 0; d < DIM; d++)
            center_[d] = f * (center_[d] - at(v, d));
    }

    /// Writes the triangles and points of the hull.
    void collect(Hull3& out) {
        std::vector<char> on_hull(n_, 0);

        for (int i : hull_) {
            const Face& f = *faces_[i];
            std::array<int, 3> v = f.vertices;

            for (int k : v)
                on_hull[k] = 1;

            if (f.flipped)
                std::swap(v[0], v[2]);

            out.faces.push_back(v);
        }

        for (int i = n_ - 1; i >= 0; i--)
            if (on_hull[i])
                out.points.push_back(i);
    }
};

} // namespace

bool quick_hull3(
    int n,
    const double* xyz,
    double tolerance,
    Hull3& out
) {
    if (n <= DIM || !std::all_of(xyz, xyz + 3 * n, [](double v) {
            return std::isfinite(v);
        }))
        return false;

    try {
        QuickHull(n, xyz, tolerance).run(out);
        return true;
    } catch (const std::out_of_range&) {
        return false; // no simplex, or an adjacency that numerical noise has broken
    }
}

} // namespace on_core
