# Ticket 005: LRU Eviction

## Status

Implementation and tests complete; pending review

## Depends on

Ticket 004

## Objective

Evict the least recently used unpinned page when the buffer pool is full.

## Acceptance criteria

- The least recently used eligible page is selected.
- Pinned pages are skipped.
- Dirty victims are flushed before reuse.
- The no-evictable-frame case returns a clear error.
- Eviction behavior is covered by deterministic tests.

## Outcome

Implemented in `Project/include/agent_storage/lru_replacer.h` and
`Project/include/agent_storage/buffer_pool.h`. `LruReplacer` keeps evictable
frames in an intrusive doubly linked list ordered from least recently used to
most recently used. Each frame owns a node in a vector sized once at
construction, so pin, unpin, and evict are O(1) and never allocate.

When `fetch_page` misses or `new_page` needs a frame, the buffer pool uses an
empty frame first and otherwise the least recently used evictable frame. If
every frame is pinned, it throws `std::runtime_error` before reading or
allocating a disk page, so the database file does not grow. A fetch miss reads
the requested page before reusing a victim, so a failed read leaves the cached
pages untouched. `new_page` writes back a dirty victim before allocating, so a
failed write-back does not grow the file. A dirty victim is written and synced
before it is removed from the page table and the replacer, and it is marked
clean only after both succeed. If the write-back throws, the victim stays
resident and dirty. A frame becomes evictable, at the most recently used end,
only when its last pin is released; fetching a resident page removes it from
the replacer.

Verified with GCC 15.3.1 and Clang 21.1.8 using:

```bash
cmake -S Project -B Project/build -DAGENT_STORAGE_BUILD_TESTS=ON -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
cmake --build Project/build -j2
ctest --test-dir Project/build --output-on-failure
```

Both compilers built with warnings treated as errors. CTest passed 4/4
executables. The 22 existing buffer pool and frame tests still pass, and 23 new
tests cover replacer ordering, pinned frames, recency refresh, frame 0, LRU
eviction on fetch and allocation, dirty victim write-back, re-fetching an
evicted page, a fully pinned pool, failed victim write-back on a closed disk
manager, and failed reads that must not evict.
