# Building

## Prerequisites

### Docker (recommended)

- Docker 24+
- Docker Compose v2

No host toolchain required when using Docker.

### Native build (host)

| Dependency | Version |
|------------|---------|
| Ubuntu | 22.04+ |
| LLVM / Clang | 18 |
| CMake | 3.20+ |
| Ninja | any recent |
| Python | 3.10+ (for API tests) |

Install LLVM 18 on Ubuntu:

```bash
wget -qO- https://apt.llvm.org/llvm-snapshot.gpg.key | sudo apt-key add -
echo "deb http://apt.llvm.org/jammy/ llvm-toolchain-jammy-18 main" | \
  sudo tee /etc/apt/sources.list.d/llvm.list
sudo apt update
sudo apt install -y clang-18 llvm-18-dev libclang-18-dev cmake ninja-build
pip3 install -r requirements.txt
```

---

## Docker Build

### Builder image (compile + test)

```bash
docker build --target builder -t clang-parser:builder .
```

Produces:
- `/src/build/clang_parser` binary
- Python test dependencies
- CTest suite registered in `/src/build`

### Runtime image (production)

```bash
docker build --target runtime -t clang-parser:runtime .
```

Bundles:
- `clang_parser` binary + LLVM shared libs
- `clang++-18` for PCH builds
- `parser_runtime/` and `parser_gateway/` Python packages
- `entrypoint.sh` multi-mode launcher

### Compose build (all services)

```bash
cp .env.example .env   # edit NFS paths if needed
docker compose build
```

---

## Native CMake Build

```bash
cmake -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang-18 \
  -DCMAKE_CXX_COMPILER=clang++-18 \
  -DLLVM_DIR=/usr/lib/llvm-18/lib/cmake/llvm \
  -DClang_DIR=/usr/lib/llvm-18/lib/cmake/clang

cmake --build build
```

Binary output: `build/clang_parser`

### Incremental rebuild (Docker builder with mounted source)

```bash
docker run --rm \
  -v "$(pwd)/src:/src/src" \
  -v "$(pwd)/tests:/src/tests" \
  clang-parser:builder \
  bash -c 'cd /src/build && cmake --build .'
```

---

## Running Tests

All tests run via **CTest** inside the builder image.

```bash
docker run --rm clang-parser:builder \
  bash -c 'cd /src/build && ctest --output-on-failure'
```

### Test suite

| Test | What it verifies |
|------|------------------|
| `ast_cache_test` | Cache key, meta, failed-record logic |
| `golden_sample_test` | AST/CFG output against `fixtures/sample/sample.cpp` |
| `integration_test` | End-to-end parse, cache, CFG, index |
| `runtime_api_test` | Runtime daemon HTTP API |
| `gateway_api_test` | Gateway routing, async jobs, sandbox |
| `pch_layer_test` | Vendor PCH build and reuse |
| `art_storage_test` | Large-result offload to local ART |
| `extractor_plugin_test` | Pluggable extractors, selective mode |

Run a single test:

```bash
docker run --rm clang-parser:builder \
  bash -c 'cd /src/build && ctest -R gateway_api_test --output-on-failure'
```

### Host-native tests (if built locally)

```bash
cd build && ctest --output-on-failure
```

---

## Docker Compose Services

| Service | Image target | Purpose |
|---------|-------------|---------|
| `builder` | `builder` | Compile binary to `./bin/` |
| `parser` | `runtime` | One-shot batch parse |
| `runtime` | `runtime` | Long-lived per-project daemon |
| `gateway` | `runtime` | Ingress API router |
| `redis` | `redis:7-alpine` | Runtime registry (optional) |
| `minio` | `minio/minio` | S3-compatible ART storage |

Start the builder service to compile into `./bin/clang_parser`:

```bash
docker compose run --rm builder
```

---

## Troubleshooting

### `undefined reference to llvm::...` at link time

Do not link `LLVM Support` into `parser_core` separately — `clangTooling` already pulls it in. Linking twice causes runtime crashes.

### Parser cannot find source files with `compile_commands.json`

Paths in `compile_commands.json` must match the mount path inside the container. Mount project directories at their **absolute host paths**:

```bash
docker run --rm \
  -v /home/user/myproject:/home/user/myproject:ro \
  clang-parser:runtime \
  /home/user/myproject -func=main::run
```

### NFS mount fails in Compose

For local development, replace the `source_nfs` volume with a bind mount in `docker-compose.yml`:

```yaml
volumes:
  - ./sample:/input:ro
```