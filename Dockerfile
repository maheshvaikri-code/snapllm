# The web UI is the same for every kind of computer, so it is built only once
FROM --platform=$BUILDPLATFORM node:22-bookworm-slim AS ui

WORKDIR /src/desktop-app
COPY desktop-app/package.json desktop-app/package-lock.json ./
RUN npm ci --ignore-scripts
COPY desktop-app/ ./
RUN npm run build

FROM ubuntu:22.04 AS build

ARG SNAPLLM_CUDA=OFF
ARG SNAPLLM_ENABLE_DIFFUSION=ON
ARG SNAPLLM_ENABLE_MULTIMODAL=ON

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    git \
    libssl-dev \
    pkg-config \
    python3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

# On ARM, llama.cpp's portable default leaves out the instructions that make
# quantized models fast. This baseline covers Apple Silicon, AWS Graviton2 or
# later, Ampere and Raspberry Pi 5, but not Raspberry Pi 4 or older.
RUN if [ "$(dpkg --print-architecture)" = "arm64" ]; then \
        ARCH_FLAGS="-DGGML_CPU_ARM_ARCH=armv8.2-a+dotprod+fp16"; \
    fi; \
    cmake -B build -DCMAKE_BUILD_TYPE=Release \
    -DGGML_NATIVE=OFF \
    -DSNAPLLM_HTTPS=ON \
    ${ARCH_FLAGS:-} \
    -DSNAPLLM_CUDA=${SNAPLLM_CUDA} \
    -DSNAPLLM_ENABLE_DIFFUSION=${SNAPLLM_ENABLE_DIFFUSION} \
    -DSNAPLLM_ENABLE_MULTIMODAL=${SNAPLLM_ENABLE_MULTIMODAL} \
    -DSNAPLLM_ENABLE_PYTHON_BINDINGS=OFF

# One job per core, but at least 2 GB of memory for each. Docker on a Mac often has
# many cores and little memory, and the build is killed if it runs out.
RUN jobs="$(awk -v cores="$(nproc)" '/^MemTotal:/ { m = int($2 / 2000000); if (m < 1) m = 1; print (m < cores ? m : cores) }' /proc/meminfo)"; \
    echo "Building with $jobs jobs"; \
    cmake --build build --config Release --target snapllm_cli -j"$jobs"

FROM ubuntu:22.04 AS runtime

ARG SNAPLLM_VERSION=dev
LABEL org.opencontainers.image.title="SnapLLM" \
      org.opencontainers.image.description="Local multi-model inference API" \
      org.opencontainers.image.version="${SNAPLLM_VERSION}" \
      org.opencontainers.image.source="https://github.com/maheshvaikri-code/snapllm"

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    libgomp1 \
    libssl3 \
    wget \
    && rm -rf /var/lib/apt/lists/*

ENV SNAPLLM_MODELS_PATH=/models
ENV SNAPLLM_NETWORK_GUARD=loopback-port-publish
# Where browsers may open the web UI. Set it to your own address, or for another port.
ENV SNAPLLM_CORS_ORIGINS=http://localhost:6930,http://127.0.0.1:6930

WORKDIR /app

# docker-compose.yml and the documentation rely on the number 999
RUN groupadd --system snapllm \
    && useradd --system --uid 999 --gid snapllm --home-dir /app --shell /usr/sbin/nologin snapllm \
    && mkdir -p /workspace /models /app/.config/snapllm \
    && chown -R snapllm:snapllm /app /workspace /models

COPY --from=build /src/build/bin/snapllm /usr/local/bin/snapllm
COPY --from=ui /src/desktop-app/dist /usr/local/ui
COPY LICENSE THIRD_PARTY_LICENSES.txt /usr/share/doc/snapllm/

USER snapllm:snapllm

EXPOSE 6930

HEALTHCHECK --interval=10s --timeout=3s --start-period=20s --retries=3 \
  CMD ["/bin/sh", "-c", "wget -qO- http://127.0.0.1:6930/health >/dev/null || wget -qO- --no-check-certificate https://127.0.0.1:6930/health >/dev/null || exit 1"]

CMD ["snapllm", "--server", "--host", "0.0.0.0", "--port", "6930", "--workspace-root", "/workspace"]
