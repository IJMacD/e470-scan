# Multi-stage build for the eSCL CHMP gateway.
# Build from repo root: docker build -f escl/Dockerfile -t e470-escl .

FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential pkg-config libcurl4-openssl-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY libchmp/ libchmp/
COPY escl/ escl/
COPY Makefile .
RUN make escl

FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
        libcurl4 ca-certificates \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/build/e470-escl /usr/local/bin/e470-escl
# Required at runtime: -e PRINTER_HOST=<scanner IP>
EXPOSE 8080
USER nobody
ENTRYPOINT ["/usr/local/bin/e470-escl"]
CMD ["--port", "8080"]
