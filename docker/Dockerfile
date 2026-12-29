# syntax=docker/dockerfile:1
FROM debian:bookworm-slim AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake curl unzip xz-utils pkg-config \
    libcurl4-openssl-dev libssl-dev python3 ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src

RUN mkdir -p /src/out/deps && cd /src/out/deps \
    && curl -fsSL https://github.com/nodejs/llhttp/archive/refs/tags/release/v9.3.0.tar.gz | tar xz \
    && curl -fsSL https://www.sqlite.org/2025/sqlite-amalgamation-3500400.zip -o sqlite.zip \
    && unzip -q sqlite.zip && rm sqlite.zip \
    && curl -fsSL https://github.com/chriskohlhoff/asio/archive/refs/tags/asio-1-32-0.tar.gz | tar xz \
    && curl -fsSL https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp -o json.hpp

COPY CMakeLists.txt /src/
COPY cmake /src/cmake
COPY config /src/config
COPY components /src/components
COPY apps/gateway /src/apps/gateway

RUN cmake -S /src -B /build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    && cmake --build /build -j"$(nproc)"

COPY apps/console /src/apps/console

RUN cmake -S /src -B /build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    && cmake --build /build -j"$(nproc)"

FROM debian:bookworm-slim AS runtime

ARG NODE_VERSION=24.24.0

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates curl libcurl4 libssl3 tor socat python3 sqlite3 procps iproute2 iputils-ping jq xz-utils \
    && rm -rf /var/lib/apt/lists/*

RUN curl -fsSL "https://nodejs.org/dist/v${NODE_VERSION}/node-v${NODE_VERSION}-linux-x64.tar.xz" \
    | tar -xJ -C /usr/local --strip-components=1 \
    && npm install -g --ignore-scripts 9router@0.6.5 \
    && mkdir -p /opt/9router-runtime \
    && cd /opt/9router-runtime \
    && npm init -y >/dev/null 2>&1 \
    && npm install wreq-js@^3.3.0 sql.js@1.14.1 --no-audit --no-fund \
    && npm cache clean --force

RUN curl -fsSL -o /usr/local/bin/psiphon-tunnel-core \
      https://raw.githubusercontent.com/Psiphon-Labs/psiphon-tunnel-core-binaries/master/linux/psiphon-tunnel-core-x86_64 \
    && chmod +x /usr/local/bin/psiphon-tunnel-core \
    && curl -fsSL https://github.com/MetaCubeX/mihomo/releases/download/v1.19.36/mihomo-linux-amd64-compatible-v1.19.36.gz \
      | gzip -d > /usr/local/bin/mihomo \
    && chmod +x /usr/local/bin/mihomo \
    && curl -fsSL https://github.com/pufferffish/wireproxy/releases/download/v1.1.3/wireproxy_linux_amd64.tar.gz \
      | tar -xz -C /usr/local/bin wireproxy \
    && chmod +x /usr/local/bin/wireproxy \
    && curl -fsSL -o /usr/local/bin/wgcf \
      https://github.com/ViRb3/wgcf/releases/download/v2.3.1/wgcf_2.3.1_linux_amd64 \
    && chmod +x /usr/local/bin/wgcf

WORKDIR /app
COPY --from=builder /build/anydrip /app/anydrip
COPY apps/console /app/apps/console
COPY docker /app/docker

RUN mkdir -p /data/anydrip/sources /data/9router /data/psiphon /data/tor /data/warp /data/logs \
    && chmod +x /app/docker/entrypoint.sh /app/docker/*.py

ENV HOME=/data \
    DATA_DIR=/data/9router \
    ANYDRIP_DATA=/data \
    ANYDRIP_STATE=/data/anydrip \
    ANYDRIP_SOURCES=/data/anydrip/sources \
    ANYDRIP_UI=/app/apps/console

VOLUME ["/data"]
EXPOSE 20128 20150 20151

ENTRYPOINT ["/app/docker/entrypoint.sh"]
