# OpenNest worker image: the static opennest_job binary on a distroless base (no shell, no package manager).
# Build from the REPOSITORY ROOT (the build needs src/cpp/collision next to src/cpp/command_line):
#
#     docker build -f src/cpp/command_line/Dockerfile -t opennest-job:0.1.0 .
#
# Run one job (job.json in the current directory, result written next to it):
#
#     docker run --rm --cpus 4 --memory 4g --network none -v "$PWD:/work" opennest-job:0.1.0 \
#         /work/job.json /work/result.json --events /work/events.ndjson --max-wall 900
#
# The container stops on SIGTERM with the best-so-far layout written (`docker stop` sends SIGTERM).

FROM ubuntu:24.04 AS build
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends g++ cmake make \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY src/cpp/collision/geometry          src/cpp/collision/geometry
COPY src/cpp/collision/solver            src/cpp/collision/solver
COPY src/cpp/collision/nest_physics_capi.cpp src/cpp/collision/nest_physics_capi.h src/cpp/collision/
COPY src/cpp/third_party/clipper2          src/cpp/third_party/clipper2
COPY src/cpp/core/clearance.cpp src/cpp/core/clearance.h src/cpp/core/ring_math.cpp src/cpp/core/ring_math.h src/cpp/core/ring_index.h src/cpp/core/
COPY src/cpp/command_line                       src/cpp/command_line
ARG OPENNEST_JOB_VERSION=0.1.0
RUN cmake -S src/cpp/command_line -B /build -DCMAKE_BUILD_TYPE=Release -DOPENNEST_JOB_STATIC=ON \
          -DOPENNEST_JOB_VERSION=${OPENNEST_JOB_VERSION} \
 && cmake --build /build -j"$(nproc)" \
 && strip /build/opennest_job \
 && /build/opennest_job --version \
 && /build/opennest_job src/cpp/command_line/examples/small.json /tmp/smoke.json --quiet

FROM gcr.io/distroless/static-debian12:nonroot
COPY --from=build /build/opennest_job /usr/local/bin/opennest_job
USER nonroot
ENTRYPOINT ["/usr/local/bin/opennest_job"]
