#include "box_packing.h"

#include <memory>
#include <random>
#include <stdexcept>

namespace on_core {
namespace {

enum class Split { ShorterLeftover, LongerLeftover };

bool splits_horizontally(Split split, const Decimal& w, const Decimal& h) {
    return split == Split::ShorterLeftover ? w <= h : w > h;
}

[[noreturn]] void broken(const char* what) { throw std::runtime_error(what); }

struct Rect {
    Decimal width, height, x, y;
    bool placed = false;
};

// Guillotine packing of rectangles into the floor of a shelf, best area fit.
class Floor {
public:
    Floor(const Decimal& width, const Decimal& height) : width_(width), height_(height) { add({width, height, 0, 0}); }

    void insert(Rect& r) {
        const int at = find(r);
        if (at < 0) return;
        const Rect f = free_[at];
        const bool horizontal = splits_horizontally(Split::LongerLeftover, f.width - r.width, f.height - r.height);
        Rect bottom{horizontal ? f.width : r.width, f.height - r.height, f.x, f.y + r.height};
        Rect right{f.width - r.width, horizontal ? r.height : f.height, f.x + r.width, f.y};
        if (bottom.width > 0 && bottom.height > 0) add(bottom);
        if (right.width > 0 && right.height > 0) add(right);
        free_.erase(free_.begin() + at);
    }

private:
    Decimal width_, height_;
    std::vector<Rect> free_;

    void add(const Rect& r) {
        if (r.x < 0 || r.y < 0 || r.x + r.width > width_ || r.y + r.height > height_) broken("free area outside the bin");
        free_.push_back(r);
    }

    int find(Rect& r) const {
        const Decimal w = r.width, h = r.height, area = w * h;
        Decimal best;
        int found = -1;
        for (int i = 0; i < static_cast<int>(free_.size()); i++) {
            const Rect& f = free_[i];
            const auto take = [&](const Decimal& rw, const Decimal& rh) { r = {rw, rh, f.x, f.y, true}; found = i; };
            if (w == f.width && h == f.height) { take(w, h); break; }
            if (h == f.width && w == f.height) { take(h, w); break; }
            const bool upright = w <= f.width && h <= f.height, turned = h <= f.width && w <= f.height;
            if (!upright && !turned) continue;
            const Decimal score = f.width * f.height - area;
            if (found >= 0 && !(score < best)) continue;
            best = score;
            if (upright) take(w, h); else take(h, w);
        }
        return found;
    }
};

class Packer {
public:
    virtual ~Packer() = default;
    void insert(Cuboid& c) {
        if (c.weight + weight_ > bin_.weight) return;
        place(c);
        if (c.placed) weight_ = weight_ + c.weight;
    }

protected:
    Packer(const Bin& bin, bool tilt) : bin_(bin), tilt_(tilt) {}
    virtual void place(Cuboid& c) = 0;
    const Bin bin_;
    const bool tilt_;

private:
    Decimal weight_;
};

class ShelfPacker : public Packer {
public:
    ShelfPacker(const Bin& bin, bool tilt, bool first_fit) : Packer(bin, tilt), first_fit_(first_fit) { start_shelf(0); }

protected:
    void place(Cuboid& c) override {
        for (size_t i = first_fit_ ? 0 : shelves_.size() - 1; i < shelves_.size(); i++)
            if (put(shelves_[i], c)) return;

        const auto [lo, mid, hi] = sorted_edges(c);
        const Decimal options[3][3] = {{mid, hi, lo}, {hi, mid, lo}, {mid, lo, hi}};
        for (const auto& o : options) {
            if (!tilt_ && !(c.height == o[1])) continue;
            c.width = o[0];
            c.height = o[1];
            c.depth = o[2];
            const Shelf& last = shelves_.back();
            if (last.start + last.height + c.height > bin_.height) continue;
            start_shelf(c.height);
            if (put(shelves_.back(), c)) return;
        }
    }

private:
    struct Shelf { Decimal start, height; Floor floor; };
    std::vector<Shelf> shelves_;
    Decimal current_;
    bool first_fit_;

    static std::array<Decimal, 3> sorted_edges(const Cuboid& c) {
        std::array<Decimal, 3> e{c.width, c.height, c.depth};
        std::sort(e.begin(), e.end());
        return e;
    }

    void start_shelf(const Decimal& height) {
        if (!shelves_.empty()) current_ = current_ + shelves_.back().height;
        shelves_.push_back({current_, height, Floor(bin_.width, bin_.depth)});
    }

    bool put(Shelf& shelf, Cuboid& c) {
        const auto [lo, mid, hi] = sorted_edges(c);
        // Vertical edge first, then the two on the floor; tallest first.
        const Decimal options[3][3] = {{hi, mid, lo}, {mid, lo, hi}, {lo, mid, hi}};
        for (const auto& o : options) {
            if (o[0] > shelf.height || (!tilt_ && !(o[0] == c.height))) continue;
            Rect r{o[1], o[2], 0, 0};
            shelf.floor.insert(r);
            if (!r.placed) continue;
            c.placed = true;
            c.width = r.width;
            c.height = o[0];
            c.depth = r.height;
            c.x = r.x;
            c.y = shelf.start;
            c.z = r.y;
            return true;
        }
        return false;
    }
};

class GuillotinePacker : public Packer {
public:
    GuillotinePacker(const Bin& bin, bool tilt, Split split) : Packer(bin, tilt), split_(split) {
        add({bin.width, bin.height, bin.depth, 0, 0, 0, 0});
    }

protected:
    void place(Cuboid& c) override {
        const int at = find(c);
        if (at < 0) return;
        const Cuboid f = free_[at];
        const bool horizontal = splits_horizontally(split_, f.width - c.width, f.depth - c.depth);
        add({horizontal ? f.width : c.width, c.height, f.depth - c.depth, 0, f.x, f.y, f.z + c.depth});
        add({f.width - c.width, c.height, horizontal ? c.depth : f.depth, 0, f.x + c.width, f.y, f.z});
        add({f.width, f.height - c.height, f.depth, 0, f.x, f.y + c.height, f.z});
        free_.erase(free_.begin() + at);
    }

private:
    std::vector<Cuboid> free_;
    Split split_;

    void add(const Cuboid& f) {
        if (!(f.width > 0 && f.height > 0 && f.depth > 0) && !free_.empty()) return;
        if (f.x < 0 || f.y < 0 || f.z < 0 || f.x + f.width > bin_.width || f.y + f.height > bin_.height ||
            f.z + f.depth > bin_.depth) broken("free space outside the bin");
        free_.push_back(f);
    }

    // The free space whose floor plus the box's current height is lowest. The height compared is the one of
    // the best orientation so far, not of the one being tried, as in the original.
    int find(Cuboid& c) const {
        const Decimal w = c.width, h = c.height, d = c.depth;
        const Decimal options[6][3] = {{w, h, d}, {w, d, h}, {d, h, w}, {d, w, h}, {h, w, d}, {h, d, w}};
        const bool tilted[6] = {false, true, false, true, true, true};
        Decimal best;
        int found = -1;
        for (int i = 0; i < static_cast<int>(free_.size()); i++) {
            const Cuboid& f = free_[i];
            for (int k = 0; k < 6; k++) {
                const auto& o = options[k];
                if ((tilted[k] && !tilt_) || o[0] > f.width || o[1] > f.height || o[2] > f.depth) continue;
                const Decimal score = f.y + c.height;
                if (found >= 0 && !(score < best)) continue;
                best = score;
                found = i;
                c.width = o[0]; c.height = o[1]; c.depth = o[2];
                c.x = f.x; c.y = f.y; c.z = f.z;
                c.placed = true;
            }
        }
        return found;
    }
};

std::unique_ptr<Packer> make_packer(int kind, const Bin& bin, bool tilt) {
    if (kind < 2) return std::make_unique<ShelfPacker>(bin, tilt, kind == 0);
    return std::make_unique<GuillotinePacker>(bin, tilt, kind == 2 ? Split::LongerLeftover : Split::ShorterLeftover);
}

Decimal volume(const Cuboid& c) { return c.width * c.height * c.depth; }

template <class Key>
std::vector<Cuboid> sorted_down(std::vector<Cuboid> boxes, Key key) {
    std::stable_sort(boxes.begin(), boxes.end(), [&](const Cuboid& a, const Cuboid& b) { return key(a) > key(b); });
    return boxes;
}

void verify(const Bin& bin, const std::vector<Cuboid>& boxes) {
    Decimal weight;
    const auto apart = [](const Decimal& a, const Decimal& alen, const Decimal& b, const Decimal& blen) {
        return !(a < b + blen) || !(b < a + alen);
    };
    for (size_t i = 0; i < boxes.size(); i++) {
        const Cuboid& a = boxes[i];
        weight = weight + a.weight;
        if (a.x < 0 || a.y < 0 || a.z < 0 || a.x + a.width > bin.width || a.y + a.height > bin.height ||
            a.z + a.depth > bin.depth) broken("box outside the bin");
        for (size_t j = i + 1; j < boxes.size(); j++) {
            const Cuboid& b = boxes[j];
            if (!apart(a.x, a.width, b.x, b.width) && !apart(a.y, a.height, b.y, b.height) &&
                !apart(a.z, a.depth, b.z, b.depth)) broken("boxes overlap");
        }
    }
    if (weight > bin.weight) broken("bin too heavy");
}

} // namespace

std::vector<std::vector<Cuboid>> pack_boxes(const Bin& bin, std::vector<Cuboid> pending, bool tilt, int shuffles) {
    std::vector<std::vector<Cuboid>> bins;
    std::mt19937 random(1);
    while (!pending.empty()) {
        std::vector<Cuboid> best, remaining;
        Decimal best_rate;
        for (int kind = 0; kind < 4; kind++) {
            for (int order = 0; order < 3 + shuffles; order++) {
                std::vector<Cuboid> boxes = pending;
                if (order == 1) {
                    boxes = sorted_down(boxes, [](const Cuboid& c) { return std::max(std::max(c.width, c.height), c.depth); });
                } else if (order == 2) {
                    boxes = sorted_down(boxes, volume);
                } else if (order > 2) {
                    for (size_t i = boxes.size(); i > 1; i--) std::swap(boxes[i - 1], boxes[random() % i]);
                }
                const auto packer = make_packer(kind, bin, tilt);
                for (Cuboid& c : boxes) packer->insert(c);

                std::vector<Cuboid> packed, rest;
                Decimal sum;
                for (const Cuboid& c : boxes) {
                    (c.placed ? packed : rest).push_back(c);
                    if (c.placed) sum = sum + volume(c);
                }
                if (packed.empty()) break;
                const Decimal rate = sum / (bin.width * bin.height * bin.depth);
                if (best.empty() || rate > best_rate) {
                    best = std::move(packed);
                    remaining = std::move(rest);
                    best_rate = rate;
                }
            }
        }
        if (best.empty()) broken("a box does not fit the bin");
        verify(bin, best);
        bins.push_back(std::move(best));
        // A box that was not placed may have been turned while trying; the original keeps that.
        pending = std::move(remaining);
    }
    return bins;
}

} // namespace on_core
