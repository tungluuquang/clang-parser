# Clang Parser

C++ program analysis stack built on **LLVM 18 LibTooling**, with gateway/runtime services for production parsing at scale.

| Version | Value |
|---------|-------|
| Parser | `1.4.0` |
| Schema | `1.0` |
| LLVM | 18 |

## Documentation

Full build, usage, API, and architecture docs live in **[docs/](docs/README.md)**.

```bash
docker compose build
docker compose up gateway runtime redis minio
```

## Repository Layout

```
clang-setup/
├── src/                  # C++ parser core (clang_parser)
├── parser_runtime/       # Per-project runtime daemon
├── parser_gateway/       # Ingress router
├── schemas/              # JSON API contracts
├── tests/                # CTest + integration tests
├── fixtures/sample/      # Golden test fixture
├── docs/                 # Documentation
├── Dockerfile
├── docker-compose.yml
└── entrypoint.sh
```