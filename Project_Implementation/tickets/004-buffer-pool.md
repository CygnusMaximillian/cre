# Ticket 004: Buffer Pool and Pinning

## Status

Implementation and tests complete; pending review

## Depends on

Ticket 003

## Objective

Add an in-memory buffer pool that manages page frames, dirty state, and pin counts.

## Tasks

- Implement frame storage and page-table mappings.
- Implement fetch, create, unpin, and flush operations.
- Track dirty pages and pin counts.
- Prevent eviction of pinned pages.
- Add tests for repeated fetches and dirty-page flushes.

## Acceptance criteria

- The same page maps to one frame while resident.
- A pinned page cannot be evicted.
- Dirty pages are written back when flushed.
- Missing pages are loaded through the disk manager.

## Outcome

Implemented in `Project/include/agent_storage/buffer_pool.h`. `Frame` owns an
optional page with a pin count and dirty flag. `BufferPool` keeps a fixed set
of frames and a page table, and supports `fetch_page`, `new_page`,
`unpin_page`, `flush_page`, and `flush_all`. A resident page always maps to
one frame, pinned frames report that they cannot be evicted, missing pages are
read through the disk manager, and dirty pages are written back and synced on
flush. A dirty frame is marked clean only after its write and sync succeed.

No eviction policy exists yet, so a full pool rejects allocation and fetch of
non-resident pages without growing the database file. Eviction is Ticket 005.
If disk allocation succeeds and installing the page then fails, the allocated
disk page stays allocated because the disk manager has no deallocation API.

Verified with GCC 15.3.1 and Clang 21.1.8 using:

```bash
cmake -S Project -B Project/build -DAGENT_STORAGE_BUILD_TESTS=ON -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
cmake --build Project/build -j2
ctest --test-dir Project/build --output-on-failure
```

Both compilers built with warnings treated as errors. CTest passed 3/3
executables, including 22 buffer pool and frame tests covering allocation,
repeated fetches, frame 0, a full pool, unpin rules, dirty-page flushes,
partially full `flush_all`, and closed disk manager errors.

