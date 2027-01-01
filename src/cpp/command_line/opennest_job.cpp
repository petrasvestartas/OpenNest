// opennest_job: reads a nesting job as JSON, solves it with nest_physics and writes the result as
// JSON.
//
//     opennest_job <job.json|-> <result.json|-> [--events <events.ndjson>] [--events-layout]
//                  [--interval <s>] [--max-wall <s>] [--quiet]
//
// Every field: FORMAT.md. Exit codes: 0 ok or partial (see "status"), 1 error, 2 usage, 124 stopped
// by time or signal, with the best layout written.
#include <chrono>
#include <csignal>
#include <exception>
#include <iostream>
#include <string>

#include "opennest_job/files_and_options.hpp"
#include "opennest_job/job_run.hpp"
#include "opennest_job/read_job.hpp"
#include "opennest_job/safe_outlines.hpp"

using namespace opennest_job;

namespace {

std::string ring_json(const Ring& r) {
    std::string o = "[";

    for (size_t k = 0; k + 1 < r.size(); k += 2)
        o += (k ? ",[" : "[") + js::number(r[k]) + "," + js::number(r[k + 1]) + "]";

    return o + "]";
}

/// For debugging: the exact rings the solver receives, after the clearances.
std::string geometry_json(const Job& job) {
    std::string d = "{\"parts\":[";

    for (size_t k = 0; k < job.parts.size(); ++k) {
        const PartSpec& part = job.parts[k];
        d += (k ? "," : "") + std::string("{\"id\":") + js::dump(part.id) +
             ",\"outer\":" + ring_json(part.outer) + ",\"holes\":[";

        for (size_t h = 0; h < part.holes.size(); ++h)
            d += (h ? "," : "") + ring_json(part.holes[h]);

        d += "]}";
    }

    d += "],\"sheets\":[";

    for (size_t k = 0; k < job.sheets.size(); ++k)
        d += (k ? "," : "") + std::string("{\"outer\":") + ring_json(job.sheets[k].outer) + "}";

    return d + "]}\n";
}

/// Writes a result file with the error; returns the exit code.
int fail_result(const std::string& path, const std::string& msg) {
    std::cerr << "opennest_job: error: " << msg << "\n";
    const std::string doc = std::string("{\"schema\":") + js::quote(kResultSchema) +
                            ",\"status\":\"error\",\"error\":" + js::quote(msg) +
                            ",\"placements\":[]}\n";

    try {
        write_atomic(path, doc);
    } catch (const std::exception& e) {
        std::cerr << "opennest_job: " << e.what() << "\n";
    }

    return 1;
}

} // namespace

/// Reads the job, solves it and writes the result.
int main(int argc, char** argv) {
    const JobRun::Time start = std::chrono::steady_clock::now();
    const Options opt = parse_args(argc, argv);
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    Job drawn;

    try {
        drawn = read_job(js::parse(read_all(opt.in)));
    } catch (const std::exception& e) {
        return fail_result(opt.out, std::string("invalid job: ") + e.what());
    }

    Job job = drawn;

    if (std::string err = prepare_geometry(job); !err.empty())
        return fail_result(opt.out, "invalid job: " + err);

    try {
        if (!opt.dump_geometry.empty())
            write_atomic(opt.dump_geometry, geometry_json(job));

        return JobRun(
            opt,
            drawn,
            job,
            start
        )
            .run();
    } catch (const std::exception& e) {
        return fail_result(opt.out, e.what());
    }
}
