# Building the project

From the repository root:

```bash
cmake -S Project -B Project/build -DAGENT_STORAGE_BUILD_TESTS=ON
cmake --build Project/build
ctest --test-dir Project/build --output-on-failure
```

The first configure downloads GoogleTest at a pinned commit when tests are enabled.

The initial structure contains:

- `agent_storage`: the library target for storage-engine code
- `agent_storage_smoke_test`: the GoogleTest smoke-test executable
- `CTest`: test discovery and execution
- `include/`: public headers
- `src/`: implementation files
- `tests/`: test files
