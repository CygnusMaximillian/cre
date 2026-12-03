# Ticket 002: Page Format and Serialization

## Status

Complete

## Depends on

Ticket 001

## Objective

Define a fixed-size page abstraction and safe serialization boundaries.

## Tasks

- Choose and document the initial page size.
- Define page ID and page header types.
- Implement bounded read/write access.
- Add serialization and deserialization tests.
- Reject invalid page sizes, offsets, and lengths.

## Acceptance criteria

- A page round-trips through serialization without data loss.
- Out-of-bounds access is rejected by tests.
- The format is documented and versioned or clearly marked experimental.
- No raw pointer lifetime crosses the page API boundary.

## Outcome

Implemented in commit `5a4a582`. Version 1 uses 4,096-byte pages with a
16-byte big-endian header and 4,080-byte data area, documented in
`Project/PAGE_FORMAT.md`. The API copies bytes into and out of caller-owned
buffers and rejects out-of-bounds access and malformed serialized pages.

Verified from a clean build directory with:

```bash
cmake -S Project -B Project/build -DAGENT_STORAGE_BUILD_TESTS=ON -DCMAKE_CXX_FLAGS=-Werror
cmake --build Project/build -j2
ctest --test-dir Project/build --output-on-failure
```

Configure and build succeeded with warnings treated as errors. CTest passed:
2/2 executables, including four Page tests covering a full-data round trip,
nonzero offsets, bounds rejection, and malformed page rejection.
