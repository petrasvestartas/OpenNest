// Options of the command line, reading and writing of files, and the log of events.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>

#include "job_model.hpp"

namespace opennest_job {

/// Name and version of the compiler, for the result file.
inline std::string compiler_id() {
#if defined(__clang__)
    return std::string("clang ") + __clang_version__;
#elif defined(__GNUC__)
    return std::string("gcc ") + __VERSION__;
#elif defined(_MSC_VER)
    return "msvc " + std::to_string(_MSC_FULL_VER);
#else
    return "unknown";
#endif
}

/// Name of the system, for the result file.
inline std::string platform_id() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "unknown";
#endif
}

inline std::string read_all(const std::string& path) {
    if (path == "-")
        return std::string(
            std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()
        );

    std::ifstream in(path, std::ios::binary);

    if (!in)
        throw std::runtime_error("cannot open " + path);

    std::ostringstream ss;
    ss << in.rdbuf();
    std::string s = ss.str();

    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
        (unsigned char)s[2] == 0xBF)
        s.erase(0, 3); // UTF-8 BOM (PowerShell's Out-File writes one)

    return s;
}

/// Write via a temp file + rename so a reader never sees a half-written result.
inline void write_atomic(const std::string& path, const std::string& text) {
    if (path == "-") {
        std::cout << text << std::flush;
        return;
    }

    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);

        if (!out)
            throw std::runtime_error("cannot write " + tmp);

        out << text;
        out.flush();

        if (!out)
            throw std::runtime_error("write failed: " + tmp);
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);

    if (ec)
        throw std::runtime_error("cannot rename " + tmp + " -> " + path + ": " + ec.message());
}

/// Writes one line of JSON per event.
class EventLog {
public:
    explicit EventLog(const std::string& path) {
        if (!path.empty()) {
            f_ = std::fopen(path.c_str(), "wb");

            if (!f_)
                throw std::runtime_error("cannot open events file " + path);
        }
    }

    ~EventLog() {
        if (f_)
            std::fclose(f_);
    }

    void line(const std::string& json) {
        if (!f_)
            return;

        std::lock_guard<std::mutex> lk(m_);
        std::fputs(json.c_str(), f_);
        std::fputc('\n', f_);
        std::fflush(f_);
    }

private:
    std::FILE* f_ = nullptr;
    std::mutex m_;
};

/// Options of the command line.
struct Options {
    std::string in;
    std::string out;
    std::string events;
    std::string cancel_file;
    std::string dump_geometry;
    bool events_layout = false;
    bool quiet = false;
    double interval = 2.0;
    double max_wall = 0.0; // operator cap; the job's limits.wall_seconds can only lower it
    double grace = 120.0;  // after a cancel, how long the solver may take to return before the best
                           // polled layout is written and the process exits anyway
};

[[noreturn]] void usage(const char* msg) {
    if (msg)
        std::cerr << "opennest_job: " << msg << "\n";

    std::cerr
        << "usage: opennest_job <job.json|-> <result.json|-> [--events <file>] [--events-layout]\n                    [--interval <s>] [--max-wall <s>] [--grace <s>] [--cancel-file <path>] [--quiet] | --version\n";
    std::exit(2);
}

/// Reads the command line.
inline Options parse_args(int argc, char** argv) {
    Options o;
    std::vector<std::string> pos;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc)
                usage(("missing value for " + a).c_str());

            return argv[++i];
        };
        auto next_num = [&]() -> double {
            std::string v = next();
            char* end = nullptr;
            double d = std::strtod(v.c_str(), &end);

            if (end == v.c_str() || *end || !std::isfinite(d) || d < 0)
                usage(("bad value for " + a).c_str());

            return d;
        };

        if (a == "--events")
            o.events = next();
        else if (a == "--cancel-file")
            o.cancel_file = next();
        else if (a == "--dump-geometry")
            o.dump_geometry = next();
        else if (a == "--events-layout")
            o.events_layout = true;
        else if (a == "--interval")
            o.interval = next_num();
        else if (a == "--max-wall")
            o.max_wall = next_num();
        else if (a == "--grace")
            o.grace = next_num();
        else if (a == "--quiet")
            o.quiet = true;
        else if (a == "--version") {
            std::cout << "opennest_job " << OPENNEST_JOB_VERSION << " (" << platform_id().c_str()
                      << ", " << compiler_id().c_str() << ")\n";
            std::exit(0);
        } else if (a == "-h" || a == "--help")
            usage(nullptr);
        else if (a.size() > 1 && a[0] == '-' && a != "-")
            usage(("unknown option " + a).c_str());
        else
            pos.push_back(a);
    }

    if (pos.size() != 2)
        usage("expected <job.json> and <result.json>");

    o.in = pos[0];
    o.out = pos[1];

    if (o.interval < 0.05)
        o.interval = 0.05;

    return o;
}

} // namespace opennest_job
