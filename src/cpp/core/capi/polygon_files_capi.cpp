// The C functions of outlines out of files.
#include <stdexcept>
#include <string>
#include <vector>

#include "../on_core_capi.h"
#include "../prepare/polygon_file.h"

using namespace on_core;

struct on_polygons {
    std::vector<FilePolygon> polygons;
    std::string error;
};

ON_API on_polygons* on_polygons_read(const char* path, double tolerance) {
    on_polygons* out = new on_polygons;

    try {
        if (!path)
            throw std::invalid_argument("There is no path.");

        out->polygons = read_polygons(path, tolerance);
    } catch (const std::exception& e) {
        out->error = e.what();
    }

    return out;
}

ON_API void on_polygons_destroy(on_polygons* polygons) {
    delete polygons;
}

ON_API const char* on_polygons_error(const on_polygons* polygons) {
    if (polygons)
        return polygons->error.c_str();

    return "";
}

ON_API int on_polygons_counts(const on_polygons* polygons, int* out3) {
    if (!polygons || !out3)
        return ON_ERR_INPUT;

    size_t rings = 0;
    size_t points = 0;

    for (const FilePolygon& p : polygons->polygons) {
        rings += p.rings.size();

        for (const std::vector<on_core::Pt>& ring : p.rings)
            points += ring.size();
    }

    out3[0] = static_cast<int>(polygons->polygons.size());
    out3[1] = static_cast<int>(rings);
    out3[2] = static_cast<int>(points);

    return 0;
}

ON_API int on_polygons_get(
    const on_polygons* polygons,
    int* out_ring_counts,
    int* out_ring_sizes,
    double* out_xy
) {
    if (!polygons)
        return ON_ERR_INPUT;

    for (const FilePolygon& p : polygons->polygons) {
        if (out_ring_counts)
            *out_ring_counts++ = static_cast<int>(p.rings.size());

        for (const std::vector<on_core::Pt>& ring : p.rings) {
            if (out_ring_sizes)
                *out_ring_sizes++ = static_cast<int>(ring.size());

            if (!out_xy)
                continue;

            for (const Pt& q : ring) {
                *out_xy++ = q.x;
                *out_xy++ = q.y;
            }
        }
    }

    return 0;
}

ON_API const char* on_polygons_name(const on_polygons* polygons, int i) {
    const bool known = polygons && i >= 0 && i < static_cast<int>(polygons->polygons.size());

    if (known)
        return polygons->polygons[i].name.c_str();

    return "";
}
