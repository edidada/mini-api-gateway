# syntax=docker/dockerfile:1

FROM debian:bookworm-slim AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends build-essential cmake libssl-dev ca-certificates \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMINIGW_WITH_TLS=ON \
 && cmake --build build --parallel \
 && ctest --test-dir build --output-on-failure

FROM debian:bookworm-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends libssl3 ca-certificates curl \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --system --home /var/lib/minigw --shell /usr/sbin/nologin minigw \
 && mkdir -p /etc/minigw /var/log/minigw /srv/www \
 && chown -R minigw:minigw /var/log/minigw
COPY --from=build /src/build/bin/minigw /usr/local/bin/minigw
COPY --from=build /src/build/bin/libminigw.so /usr/local/lib/libminigw.so
COPY --from=build /src/build/bin/header_plugin.so /usr/local/lib/minigw/header_plugin.so
COPY --from=build /src/build/bin/maintenance_plugin.so /usr/local/lib/minigw/maintenance_plugin.so
COPY conf/gateway.conf /etc/minigw/gateway.conf
RUN ldconfig
USER minigw
EXPOSE 8080 9090
HEALTHCHECK --interval=15s --timeout=3s --retries=3 \
  CMD curl -fsS http://127.0.0.1:9090/healthz || exit 1
ENTRYPOINT ["/usr/local/bin/minigw"]
CMD ["-c", "/etc/minigw/gateway.conf"]
