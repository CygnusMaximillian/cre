#include "agent_storage/buffer_pool.h"
#include "agent_storage/lru_replacer.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace {

using agent_storage::BufferPool;
using agent_storage::DiskManager;
using agent_storage::FrameId;
using agent_storage::LruReplacer;
using agent_storage::Page;
using agent_storage::PageId;

// ---------------------------------------------------------------------------
// LruReplacer unit tests
// ---------------------------------------------------------------------------

TEST(LruReplacerTest, StartsWithNoEvictableFrames) {
    LruReplacer replacer{3};
    EXPECT_EQ(replacer.capacity(), 3U);
    EXPECT_EQ(replacer.size(), 0U);
    EXPECT_FALSE(replacer.victim().has_value());
    EXPECT_FALSE(replacer.evict().has_value());
    EXPECT_FALSE(replacer.is_evictable(0));
}

TEST(LruReplacerTest, EvictsInUnpinOrder) {
    LruReplacer replacer{3};
    replacer.unpin(2);
    replacer.unpin(0);
    replacer.unpin(1);
    EXPECT_EQ(replacer.size(), 3U);

    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{2});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{0});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{1});
    EXPECT_EQ(replacer.size(), 0U);
    EXPECT_FALSE(replacer.evict().has_value());
}

TEST(LruReplacerTest, FrameZeroCanBeEvicted) {
    LruReplacer replacer{2};
    replacer.unpin(0);
    replacer.unpin(1);
    EXPECT_TRUE(replacer.is_evictable(0));
    EXPECT_EQ(replacer.victim(), std::optional<FrameId>{0});
    EXPECT_EQ(replacer.size(), 2U);
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{0});
    EXPECT_FALSE(replacer.is_evictable(0));
}

TEST(LruReplacerTest, PinnedFramesAreSkipped) {
    LruReplacer replacer{3};
    replacer.unpin(0);
    replacer.unpin(1);
    replacer.unpin(2);

    replacer.pin(0);
    EXPECT_FALSE(replacer.is_evictable(0));
    EXPECT_EQ(replacer.size(), 2U);
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{1});

    replacer.pin(2);
    EXPECT_EQ(replacer.size(), 0U);
    EXPECT_FALSE(replacer.evict().has_value());
}

TEST(LruReplacerTest, PinningFrameThatIsNotEvictableIsNoOp) {
    LruReplacer replacer{2};
    replacer.unpin(1);
    EXPECT_NO_THROW(replacer.pin(0));
    EXPECT_NO_THROW(replacer.pin(0));
    EXPECT_EQ(replacer.size(), 1U);
    EXPECT_EQ(replacer.victim(), std::optional<FrameId>{1});
}

TEST(LruReplacerTest, RepinAndUnpinMovesFrameToMostRecentlyUsed) {
    LruReplacer replacer{3};
    replacer.unpin(0);
    replacer.unpin(1);
    replacer.unpin(2);

    // Access frame 0 again: pin removes it, unpin re-adds it as MRU.
    replacer.pin(0);
    replacer.unpin(0);

    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{1});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{2});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{0});
}

TEST(LruReplacerTest, UnpinningEvictableFrameRefreshesRecency) {
    LruReplacer replacer{3};
    replacer.unpin(0);
    replacer.unpin(1);
    replacer.unpin(2);
    replacer.unpin(0);

    EXPECT_EQ(replacer.size(), 3U);
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{1});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{2});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{0});
}

TEST(LruReplacerTest, UnlinksFramesFromMiddleOfList) {
    LruReplacer replacer{4};
    for (FrameId id = 0; id < 4; ++id) {
        replacer.unpin(id);
    }
    replacer.pin(1);
    replacer.pin(2);
    replacer.unpin(2);

    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{0});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{3});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{2});
    EXPECT_FALSE(replacer.evict().has_value());
}

TEST(LruReplacerTest, EvictedFrameCanBecomeEvictableAgain) {
    LruReplacer replacer{2};
    replacer.unpin(0);
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{0});
    replacer.unpin(1);
    replacer.unpin(0);
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{1});
    EXPECT_EQ(replacer.evict(), std::optional<FrameId>{0});
}

TEST(LruReplacerTest, RejectsFrameIdOutOfRange) {
    LruReplacer replacer{2};
    EXPECT_THROW(replacer.pin(2), std::out_of_range);
    EXPECT_THROW(replacer.unpin(2), std::out_of_range);
    EXPECT_THROW((void)replacer.is_evictable(2), std::out_of_range);
    EXPECT_EQ(replacer.size(), 0U);
}

// ---------------------------------------------------------------------------
// BufferPool eviction integration tests
// ---------------------------------------------------------------------------

std::array<std::byte, 4> pattern(std::byte seed) {
    return {seed, static_cast<std::byte>(static_cast<unsigned>(seed) + 1),
            static_cast<std::byte>(static_cast<unsigned>(seed) + 2),
            static_cast<std::byte>(static_cast<unsigned>(seed) + 3)};
}

std::array<std::byte, 4> read_bytes(const Page& page, std::size_t offset = 0) {
    std::array<std::byte, 4> bytes{};
    page.read(offset, bytes);
    return bytes;
}

class LruEvictionTest : public ::testing::Test {
 protected:
    void SetUp() override {
        const auto directory = std::filesystem::temp_directory_path();
        path_ = directory / ("agent_storage_lru_eviction_" + std::to_string(::getpid()) + "_" +
                             ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
        std::filesystem::remove(path_);
    }

    void TearDown() override {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    // Allocates count pages on disk and writes pattern(seed + id) to each.
    std::vector<PageId> create_pages(DiskManager& disk, std::size_t count, std::byte seed) {
        std::vector<PageId> ids;
        BufferPool pool{disk, count};
        for (std::size_t i = 0; i < count; ++i) {
            Page& page = pool.new_page();
            page.write(0, pattern(static_cast<std::byte>(static_cast<unsigned>(seed) + i)));
            ids.push_back(page.id());
            pool.unpin_page(page.id(), true);
        }
        pool.flush_all();
        return ids;
    }

    std::filesystem::path path_;
};

TEST_F(LruEvictionTest, EvictsLeastRecentlyUsedUnpinnedPageOnFetch) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 4, std::byte{0x10});

    BufferPool pool{disk, 3};
    for (const PageId id : {ids[0], ids[1], ids[2]}) {
        (void)pool.fetch_page(id);
        pool.unpin_page(id, false);
    }
    ASSERT_EQ(pool.resident_count(), 3U);

    (void)pool.fetch_page(ids[3]);
    EXPECT_EQ(pool.resident_count(), 3U);
    EXPECT_TRUE(pool.contains(ids[3]));
    EXPECT_FALSE(pool.contains(ids[0]));
    EXPECT_TRUE(pool.contains(ids[1]));
    EXPECT_TRUE(pool.contains(ids[2]));
    pool.unpin_page(ids[3], false);

    // ids[1] is now the least recently used page.
    (void)pool.fetch_page(ids[0]);
    EXPECT_FALSE(pool.contains(ids[1]));
    EXPECT_TRUE(pool.contains(ids[2]));
    EXPECT_TRUE(pool.contains(ids[3]));
    EXPECT_TRUE(pool.contains(ids[0]));
}

TEST_F(LruEvictionTest, EvictsLeastRecentlyUsedUnpinnedPageOnNewPage) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 2, std::byte{0x10});

    BufferPool pool{disk, 2};
    (void)pool.fetch_page(ids[0]);
    pool.unpin_page(ids[0], false);
    (void)pool.fetch_page(ids[1]);
    pool.unpin_page(ids[1], false);

    Page& created = pool.new_page();
    EXPECT_EQ(created.id(), 2U);
    EXPECT_EQ(disk.page_count(), 3U);
    EXPECT_FALSE(pool.contains(ids[0]));
    EXPECT_TRUE(pool.contains(ids[1]));
    EXPECT_TRUE(pool.contains(2));
    EXPECT_EQ(pool.resident_count(), 2U);
}

TEST_F(LruEvictionTest, RefetchRefreshesRecency) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 4, std::byte{0x10});

    BufferPool pool{disk, 3};
    for (const PageId id : {ids[0], ids[1], ids[2]}) {
        (void)pool.fetch_page(id);
        pool.unpin_page(id, false);
    }

    // Re-pin and unpin ids[0], making ids[1] the least recently used page.
    (void)pool.fetch_page(ids[0]);
    pool.unpin_page(ids[0], false);

    (void)pool.fetch_page(ids[3]);
    EXPECT_TRUE(pool.contains(ids[0]));
    EXPECT_FALSE(pool.contains(ids[1]));
    EXPECT_TRUE(pool.contains(ids[2]));
    EXPECT_TRUE(pool.contains(ids[3]));
}

TEST_F(LruEvictionTest, PartiallyUnpinnedPageIsNotEvictable) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 3, std::byte{0x10});

    BufferPool pool{disk, 2};
    (void)pool.fetch_page(ids[0]);
    (void)pool.fetch_page(ids[0]);  // Two pins on ids[0].
    (void)pool.fetch_page(ids[1]);
    pool.unpin_page(ids[1], false);
    pool.unpin_page(ids[0], false);  // One pin remains on ids[0].

    // ids[1] is the only evictable page even though ids[0] was used earlier.
    (void)pool.fetch_page(ids[2]);
    EXPECT_TRUE(pool.contains(ids[0]));
    EXPECT_FALSE(pool.contains(ids[1]));
    EXPECT_TRUE(pool.contains(ids[2]));
}

TEST_F(LruEvictionTest, PinnedPagesAreNeverEvicted) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 3, std::byte{0x10});

    BufferPool pool{disk, 2};
    Page& first = pool.fetch_page(ids[0]);
    (void)pool.fetch_page(ids[1]);
    pool.unpin_page(ids[1], false);

    (void)pool.fetch_page(ids[2]);
    EXPECT_TRUE(pool.contains(ids[0]));
    EXPECT_FALSE(pool.contains(ids[1]));
    EXPECT_EQ(&pool.fetch_page(ids[0]), &first);
}

TEST_F(LruEvictionTest, ThrowsWhenAllFramesArePinnedWithoutGrowingDisk) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 3, std::byte{0x10});

    BufferPool pool{disk, 2};
    Page& first = pool.fetch_page(ids[0]);
    Page& second = pool.fetch_page(ids[1]);

    EXPECT_THROW((void)pool.fetch_page(ids[2]), std::runtime_error);
    EXPECT_THROW((void)pool.new_page(), std::runtime_error);
    EXPECT_EQ(disk.page_count(), 3U);
    EXPECT_EQ(pool.resident_count(), 2U);
    EXPECT_TRUE(pool.contains(ids[0]));
    EXPECT_TRUE(pool.contains(ids[1]));
    EXPECT_FALSE(pool.contains(ids[2]));
    EXPECT_EQ(&pool.fetch_page(ids[0]), &first);
    EXPECT_EQ(&pool.fetch_page(ids[1]), &second);

    // Releasing one pin makes that frame evictable again.
    // ids[0] holds two pins: the initial fetch and the check above.
    pool.unpin_page(ids[0], false);
    pool.unpin_page(ids[0], false);
    EXPECT_NO_THROW((void)pool.fetch_page(ids[2]));
    EXPECT_FALSE(pool.contains(ids[0]));
    EXPECT_TRUE(pool.contains(ids[2]));
}

TEST_F(LruEvictionTest, DirtyVictimIsFlushedBeforeEviction) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};

    Page& first = pool.new_page();
    const PageId first_id = first.id();
    first.write(0, pattern(std::byte{0x5A}));
    pool.unpin_page(first_id, true);

    Page& second = pool.new_page();
    pool.unpin_page(second.id(), false);

    // Allocating a third page evicts the dirty first page.
    Page& third = pool.new_page();
    pool.unpin_page(third.id(), false);
    EXPECT_FALSE(pool.contains(first_id));
    EXPECT_EQ(read_bytes(disk.read_page(first_id)), pattern(std::byte{0x5A}));

    // Re-fetching the evicted page loads the flushed contents.
    Page& reloaded = pool.fetch_page(first_id);
    EXPECT_EQ(read_bytes(reloaded), pattern(std::byte{0x5A}));
    EXPECT_TRUE(pool.contains(first_id));
}

TEST_F(LruEvictionTest, DirtyVictimIsFlushedOnFetchMiss) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 3, std::byte{0x10});

    BufferPool pool{disk, 2};
    Page& first = pool.fetch_page(ids[0]);
    first.write(4, pattern(std::byte{0x77}));
    pool.unpin_page(ids[0], true);
    (void)pool.fetch_page(ids[1]);
    pool.unpin_page(ids[1], false);

    Page& third = pool.fetch_page(ids[2]);
    EXPECT_EQ(read_bytes(third), pattern(std::byte{0x12}));
    EXPECT_FALSE(pool.contains(ids[0]));
    EXPECT_EQ(read_bytes(disk.read_page(ids[0]), 4), pattern(std::byte{0x77}));
}

TEST_F(LruEvictionTest, EvictedPageCanBeFetchedAgainAndEvictsAnotherPage) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 3, std::byte{0x30});

    BufferPool pool{disk, 1};
    Page& page = pool.fetch_page(ids[0]);
    EXPECT_EQ(read_bytes(page), pattern(std::byte{0x30}));
    pool.unpin_page(ids[0], false);

    page = pool.fetch_page(ids[1]);
    EXPECT_EQ(read_bytes(page), pattern(std::byte{0x31}));
    EXPECT_FALSE(pool.contains(ids[0]));
    pool.unpin_page(ids[1], false);

    page = pool.fetch_page(ids[0]);
    EXPECT_EQ(read_bytes(page), pattern(std::byte{0x30}));
    EXPECT_EQ(page.id(), ids[0]);
    EXPECT_FALSE(pool.contains(ids[1]));
    EXPECT_EQ(pool.resident_count(), 1U);
    pool.unpin_page(ids[0], false);

    // The reloaded page is pinned, so it is usable and not evictable.
    page = pool.fetch_page(ids[0]);
    EXPECT_NO_THROW(page.write(0, pattern(std::byte{0x01})));
    EXPECT_THROW((void)pool.fetch_page(ids[2]), std::runtime_error);
}

TEST_F(LruEvictionTest, FailedVictimFlushKeepsVictimResident) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 3, std::byte{0x10});

    BufferPool pool{disk, 2};
    Page& first = pool.fetch_page(ids[0]);
    first.write(0, pattern(std::byte{0x66}));
    pool.unpin_page(ids[0], true);
    (void)pool.fetch_page(ids[1]);
    pool.unpin_page(ids[1], false);

    disk.close();
    EXPECT_THROW((void)pool.fetch_page(ids[2]), std::logic_error);
    EXPECT_THROW((void)pool.new_page(), std::logic_error);

    EXPECT_EQ(pool.resident_count(), 2U);
    EXPECT_TRUE(pool.contains(ids[0]));
    EXPECT_TRUE(pool.contains(ids[1]));
    EXPECT_FALSE(pool.contains(ids[2]));
    EXPECT_EQ(disk.page_count(), 3U);

    // The dirty victim is still dirty, so flushing it still reaches the disk.
    EXPECT_THROW(pool.flush_page(ids[0]), std::logic_error);

    // The victim is still evictable: unpinning and re-pinning it works.
    Page& again = pool.fetch_page(ids[0]);
    EXPECT_EQ(read_bytes(again), pattern(std::byte{0x66}));
}

TEST_F(LruEvictionTest, FailedReadOfMissingPageDoesNotEvict) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 2, std::byte{0x10});

    BufferPool pool{disk, 2};
    (void)pool.fetch_page(ids[0]);
    pool.unpin_page(ids[0], false);
    (void)pool.fetch_page(ids[1]);
    pool.unpin_page(ids[1], false);

    EXPECT_THROW((void)pool.fetch_page(99), std::out_of_range);
    EXPECT_EQ(pool.resident_count(), 2U);
    EXPECT_TRUE(pool.contains(ids[0]));
    EXPECT_TRUE(pool.contains(ids[1]));
}

TEST_F(LruEvictionTest, EmptyFramesAreUsedBeforeEviction) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 3, std::byte{0x10});

    BufferPool pool{disk, 3};
    (void)pool.fetch_page(ids[0]);
    pool.unpin_page(ids[0], false);
    (void)pool.fetch_page(ids[1]);
    pool.unpin_page(ids[1], false);
    (void)pool.fetch_page(ids[2]);
    pool.unpin_page(ids[2], false);

    EXPECT_EQ(pool.resident_count(), 3U);
    EXPECT_TRUE(pool.contains(ids[0]));
    EXPECT_TRUE(pool.contains(ids[1]));
    EXPECT_TRUE(pool.contains(ids[2]));
}

TEST_F(LruEvictionTest, FrameZeroVictimIsEvicted) {
    DiskManager disk{path_};
    const auto ids = create_pages(disk, 2, std::byte{0x10});

    BufferPool pool{disk, 1};
    (void)pool.fetch_page(ids[0]);
    pool.unpin_page(ids[0], false);

    Page& second = pool.fetch_page(ids[1]);
    EXPECT_EQ(second.id(), ids[1]);
    EXPECT_FALSE(pool.contains(ids[0]));
    EXPECT_TRUE(pool.contains(ids[1]));
}

}  // namespace
