# ============================================================
# Stage 1: Builder — LLVM 18 + LibTooling headers
# ============================================================
FROM ubuntu:22.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y \
    wget gnupg ca-certificates software-properties-common \
 && wget -qO- https://apt.llvm.org/llvm-snapshot.gpg.key | apt-key add - \
 && echo "deb http://apt.llvm.org/jammy/ llvm-toolchain-jammy-18 main" \
    > /etc/apt/sources.list.d/llvm.list \
 && apt-get update && apt-get install -y \
    libclang-18-dev \
    libclang-cpp18-dev \
    clang-18 \
    llvm-18-dev \
    cmake \
    ninja-build \
    git \
    pkg-config \
    zlib1g-dev \
    libzstd-dev \
 && rm -rf /var/lib/apt/lists/*

RUN update-alternatives --install /usr/bin/clang   clang   /usr/bin/clang-18   100 \
 && update-alternatives --install /usr/bin/clang++ clang++ /usr/bin/clang++-18 100

WORKDIR /src
COPY . .

RUN cmake -B build -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=clang-18 \
      -DCMAKE_CXX_COMPILER=clang++-18 \
      -DLLVM_DIR=/usr/lib/llvm-18/lib/cmake/llvm \
      -DClang_DIR=/usr/lib/llvm-18/lib/cmake/clang \
 && cmake --build build

RUN mkdir -p /deps && \
    ldd /src/build/clang_parser \
      | awk '/ => \// {print $3}' \
      | xargs -I{} cp -L {} /deps/ && \
    cp /usr/lib/x86_64-linux-gnu/libclang-18.so.18   /deps/ && \
    cp /usr/lib/x86_64-linux-gnu/libclang-cpp.so.18.1 /deps/

# Test dependencies for CTest runtime API suite
RUN apt-get update && apt-get install -y python3-pip \
 && pip3 install --no-cache-dir -r requirements.txt \
 && rm -rf /var/lib/apt/lists/*

# ============================================================
# Stage 2: Runtime — ubuntu base + binary + bundled libs
# ============================================================
FROM ubuntu:22.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y \
    python3 \
    python3-pip \
    bash findutils \
    libstdc++-12-dev \
 && rm -rf /var/lib/apt/lists/*

COPY requirements.txt /tmp/requirements.txt
RUN pip3 install --no-cache-dir -r /tmp/requirements.txt

WORKDIR /app

COPY --from=builder /src/build/clang_parser /app/clang_parser
COPY --from=builder /usr/bin/clang-18 /usr/bin/clang-18
COPY --from=builder /usr/bin/clang++-18 /usr/bin/clang++-18
COPY --from=builder /usr/lib/llvm-18/lib/clang /app/clang-resource
COPY --from=builder /deps/ /app/libs/

RUN ln -sf /app/libs/libclang-18.so.18   /app/libs/libclang-18.so.1 \
 && ln -sf /app/libs/libclang-18.so.18   /app/libs/libclang-18.so \
 && ln -sf /app/libs/libclang-cpp.so.18.1 /app/libs/libclang-cpp.so.18 \
 && ln -sf /app/libs/libclang-cpp.so.18.1 /app/libs/libclang-cpp.so

COPY entrypoint.sh /app/entrypoint.sh
COPY parser_runtime /app/parser_runtime
COPY parser_gateway /app/parser_gateway
COPY schemas /app/schemas
COPY server.py /app/server.py
RUN chmod +x /app/entrypoint.sh /app/clang_parser

ENV LD_LIBRARY_PATH=/app/libs
ENV PYTHONPATH=/app
ENV PROJECT_ID=default
ENV CACHE_ROOT=/cache/default
ENV VOL_ROOT=/input
ENV CLANG_BINARY=/usr/bin/clang++-18
ENV CLANG_RESOURCE_DIR=/app/clang-resource
ENV ENABLE_PCH=true

VOLUME ["/input", "/output", "/cache"]

EXPOSE 8000 8080

ENTRYPOINT ["/app/entrypoint.sh"]