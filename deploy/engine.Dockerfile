# syntax=docker/dockerfile:1
# ---- build: compile the engine with the same flags CI uses
FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
      g++ cmake ninja-build ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY engine/ engine/
RUN cmake -S engine -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DLOGLENS_BUILD_TESTS=OFF -DLOGLENS_WERROR=ON \
 && cmake --build build --target loglens-engine loglens-loadgen loglens-benchtool

# ---- runtime: just the binaries, running as an unprivileged user
FROM ubuntu:24.04
RUN useradd --system --uid 10001 loglens && mkdir /data && chown loglens /data
COPY --from=build /src/build/loglens-engine /src/build/loglens-loadgen /src/build/loglens-benchtool /usr/local/bin/
USER loglens
ENV LOGLENS_DATA_DIR=/data LOGLENS_PORT=7070 LOGLENS_METRICS_PORT=9464
VOLUME /data
EXPOSE 7070 9464
# No curl in the image: probe /healthz with bash's /dev/tcp.
HEALTHCHECK --interval=10s --timeout=3s --retries=5 CMD bash -c \
  'exec 3<>/dev/tcp/127.0.0.1/9464 && printf "GET /healthz HTTP/1.0\r\n\r\n" >&3 && grep -q ok <&3'
ENTRYPOINT ["loglens-engine"]
