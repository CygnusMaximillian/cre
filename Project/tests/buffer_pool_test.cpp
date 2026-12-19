#include "agent_storage/buffer_pool.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unistd.h>

namespace {

using agent_storage::BufferPool;
using agent_storage::DiskManager;
using agent_storage::Frame;
using agent_storage::Page;
using agent_storage::PageId;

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

bool is_zero_initialized(const Page& page) {
    std::array<std::byte, agent_storage::kPageDataSize> bytes{};
    page.read(0, bytes);
    for (const std::byte value : bytes) {
        if (value != std::byte{0}) {
            return false;
        }
    }
    return true;
}

class BufferPoolTest : public ::testing::Test {
 protected:
    void SetUp() override {
        const auto directory = std::filesystem::temp_directory_path();
        path_ = directory / ("agent_storage_buffer_pool_" + std::to_string(::getpid()) + "_" +
                             ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
        std::filesystem::remove(path_);
    }

    void TearDown() override {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }

    std::filesystem::path path_;
};

TEST_F(BufferPoolTest, RejectsZeroCapacity) {
    DiskManager disk{path_};
    EXPECT_THROW((BufferPool{disk, 0}), std::invalid_argument);
}

TEST_F(BufferPoolTest, StartsEmptyWithRequestedCapacity) {
    DiskManager disk{path_};
    BufferPool pool{disk, 3};
    EXPECT_EQ(pool.capacity(), 3U);
    EXPECT_EQ(pool.resident_count(), 0U);
    EXPECT_FALSE(pool.contains(0));
}

TEST_F(BufferPoolTest, NewPageAllocatesZeroInitializedPinnedPage) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};

    Page& first = pool.new_page();
    EXPECT_EQ(first.id(), 0U);
    EXPECT_TRUE(is_zero_initialized(first));
    EXPECT_TRUE(pool.contains(0));
    EXPECT_EQ(pool.resident_count(), 1U);
    EXPECT_EQ(disk.page_count(), 1U);
    EXPECT_EQ(disk.read_page(0).serialize(), first.serialize());

    Page& second = pool.new_page();
    EXPECT_EQ(second.id(), 1U);
    EXPECT_TRUE(is_zero_initialized(second));
    EXPECT_EQ(pool.resident_count(), 2U);
    EXPECT_EQ(disk.page_count(), 2U);
}

TEST_F(BufferPoolTest, RepeatedFetchReturnsSameFrameAndPinsAgain) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};

    Page& created = pool.new_page();
    const PageId id = created.id();
    Page& fetched = pool.fetch_page(id);
    EXPECT_EQ(&created, &fetched);

    Page& fetched_again = pool.fetch_page(id);
    EXPECT_EQ(&created, &fetched_again);
    EXPECT_EQ(pool.resident_count(), 1U);

    // Three pins were taken, so three unpins succeed and a fourth fails.
    pool.unpin_page(id, false);
    pool.unpin_page(id, false);
    pool.unpin_page(id, false);
    EXPECT_THROW(pool.unpin_page(id, false), std::logic_error);
    EXPECT_TRUE(pool.contains(id));
}

TEST_F(BufferPoolTest, FetchMissLoadsExistingDiskPage) {
    DiskManager disk{path_};
    PageId id = 0;
    {
        BufferPool pool{disk, 1};
        Page& page = pool.new_page();
        id = page.id();
        page.write(0, pattern(std::byte{0x41}));
        pool.unpin_page(id, true);
        pool.flush_page(id);
    }

    BufferPool reloaded{disk, 2};
    EXPECT_FALSE(reloaded.contains(id));
    Page& page = reloaded.fetch_page(id);
    EXPECT_TRUE(reloaded.contains(id));
    EXPECT_EQ(reloaded.resident_count(), 1U);
    EXPECT_EQ(page.id(), id);
    EXPECT_EQ(read_bytes(page), pattern(std::byte{0x41}));
    EXPECT_EQ(disk.page_count(), 1U);
}

TEST_F(BufferPoolTest, FrameZeroSupportsFetchUnpinAndFlush) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};

    Page& page = pool.new_page();
    const PageId id = page.id();
    ASSERT_EQ(id, 0U);
    page.write(0, pattern(std::byte{0x10}));
    EXPECT_NO_THROW(pool.unpin_page(id, true));

    Page& refetched = pool.fetch_page(id);
    EXPECT_EQ(&page, &refetched);
    EXPECT_NO_THROW(pool.flush_page(id));
    pool.unpin_page(id, false);
    EXPECT_EQ(read_bytes(disk.read_page(id)), pattern(std::byte{0x10}));
}

TEST_F(BufferPoolTest, FullPoolRejectsAllocationAndFetchWithoutGrowingDisk) {
    DiskManager disk{path_};
    PageId on_disk = 0;
    {
        BufferPool pool{disk, 3};
        on_disk = pool.new_page().id();
        (void)pool.new_page();
        pool.unpin_page(on_disk, false);
        pool.unpin_page(1, false);
    }
    ASSERT_EQ(disk.page_count(), 2U);

    BufferPool pool{disk, 1};
    Page& resident = pool.fetch_page(on_disk);
    ASSERT_EQ(pool.resident_count(), 1U);

    EXPECT_THROW((void)pool.new_page(), std::runtime_error);
    EXPECT_EQ(disk.page_count(), 2U);
    EXPECT_THROW((void)pool.fetch_page(1), std::runtime_error);
    EXPECT_FALSE(pool.contains(1));
    EXPECT_EQ(pool.resident_count(), 1U);
    EXPECT_EQ(&pool.fetch_page(on_disk), &resident);
}

TEST_F(BufferPoolTest, FetchOfUnknownPageThrows) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    EXPECT_THROW((void)pool.fetch_page(0), std::out_of_range);
    EXPECT_EQ(pool.resident_count(), 0U);
}

TEST_F(BufferPoolTest, UnpinOfNonResidentPageThrows) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    EXPECT_THROW(pool.unpin_page(0, false), std::logic_error);
}

TEST_F(BufferPoolTest, OverUnpinThrows) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    const PageId id = pool.new_page().id();
    pool.unpin_page(id, false);
    EXPECT_THROW(pool.unpin_page(id, false), std::logic_error);
}

TEST_F(BufferPoolTest, DirtyFlagStaysSetAfterCleanUnpin) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    Page& page = pool.new_page();
    const PageId id = page.id();
    page.write(0, pattern(std::byte{0x55}));

    pool.unpin_page(id, true);
    Page& again = pool.fetch_page(id);
    EXPECT_EQ(&again, &page);
    pool.unpin_page(id, false);

    pool.flush_page(id);
    EXPECT_EQ(read_bytes(disk.read_page(id)), pattern(std::byte{0x55}));
}

TEST_F(BufferPoolTest, FlushOfNonResidentPageThrows) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    EXPECT_THROW(pool.flush_page(0), std::logic_error);
}

TEST_F(BufferPoolTest, FlushOfCleanPageIsNoOp) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    const PageId id = pool.new_page().id();
    pool.unpin_page(id, false);

    disk.close();
    EXPECT_NO_THROW(pool.flush_page(id));
    EXPECT_NO_THROW(pool.flush_all());
}

TEST_F(BufferPoolTest, FlushPagePersistsDirtyUnpinnedPage) {
    DiskManager disk{path_};
    PageId id = 0;
    {
        BufferPool pool{disk, 2};
        Page& page = pool.new_page();
        id = page.id();
        page.write(8, pattern(std::byte{0x21}));
        pool.unpin_page(id, true);
        pool.flush_page(id);

        // A second flush finds the page clean and leaves the data intact.
        pool.flush_page(id);
    }

    BufferPool reloaded{disk, 1};
    Page& page = reloaded.fetch_page(id);
    EXPECT_EQ(read_bytes(page, 8), pattern(std::byte{0x21}));
}

TEST_F(BufferPoolTest, FlushPagePersistsDirtyPinnedPageWithoutUnpinning) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    Page& page = pool.new_page();
    const PageId id = page.id();
    page.write(0, pattern(std::byte{0x31}));
    pool.unpin_page(id, true);
    Page& pinned = pool.fetch_page(id);

    pool.flush_page(id);
    EXPECT_EQ(read_bytes(disk.read_page(id)), pattern(std::byte{0x31}));
    // The page is still pinned, so it can still be mutated.
    EXPECT_NO_THROW(pinned.write(0, pattern(std::byte{0x32})));
    pool.unpin_page(id, true);
    EXPECT_THROW(pool.unpin_page(id, false), std::logic_error);
}

TEST_F(BufferPoolTest, FlushAllPersistsDirtyPagesInPartiallyFullPool) {
    DiskManager disk{path_};
    BufferPool pool{disk, 4};
    Page& first = pool.new_page();
    Page& second = pool.new_page();
    Page& clean = pool.new_page();
    first.write(0, pattern(std::byte{0x61}));
    second.write(0, pattern(std::byte{0x71}));
    pool.unpin_page(first.id(), true);
    pool.unpin_page(second.id(), true);
    pool.unpin_page(clean.id(), false);
    ASSERT_LT(pool.resident_count(), pool.capacity());

    pool.flush_all();

    EXPECT_EQ(read_bytes(disk.read_page(first.id())), pattern(std::byte{0x61}));
    EXPECT_EQ(read_bytes(disk.read_page(second.id())), pattern(std::byte{0x71}));
    EXPECT_TRUE(is_zero_initialized(disk.read_page(clean.id())));

    // Everything is clean now, so flush_all on a closed disk does nothing.
    disk.close();
    EXPECT_NO_THROW(pool.flush_all());
}

TEST_F(BufferPoolTest, FlushAllOnEmptyPoolIsNoOp) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    EXPECT_NO_THROW(pool.flush_all());
}

TEST_F(BufferPoolTest, ClosedDiskManagerRejectsMissesAndAllocation) {
    DiskManager disk{path_};
    PageId id = 0;
    {
        BufferPool pool{disk, 2};
        id = pool.new_page().id();
    }
    disk.close();

    BufferPool pool{disk, 2};
    EXPECT_THROW((void)pool.fetch_page(id), std::logic_error);
    EXPECT_FALSE(pool.contains(id));
    EXPECT_THROW((void)pool.new_page(), std::logic_error);
    EXPECT_EQ(pool.resident_count(), 0U);
    EXPECT_EQ(disk.page_count(), 1U);
}

TEST_F(BufferPoolTest, FailedFlushLeavesDirtyPageDirty) {
    DiskManager disk{path_};
    BufferPool pool{disk, 2};
    Page& first = pool.new_page();
    Page& second = pool.new_page();
    first.write(0, pattern(std::byte{0x11}));
    second.write(0, pattern(std::byte{0x22}));
    pool.unpin_page(first.id(), true);
    pool.unpin_page(second.id(), true);

    disk.close();
    EXPECT_THROW(pool.flush_page(first.id()), std::logic_error);
    EXPECT_THROW(pool.flush_all(), std::logic_error);
    // If the failed flushes had marked the pages clean, these calls would
    // return early instead of reaching the closed disk manager.
    EXPECT_THROW(pool.flush_page(first.id()), std::logic_error);
    EXPECT_THROW(pool.flush_page(second.id()), std::logic_error);
    EXPECT_EQ(pool.resident_count(), 2U);
}

TEST(FrameTest, LoadedPageStartsUnpinnedAndClean) {
    Frame frame;
    EXPECT_TRUE(frame.is_empty());
    frame.load_page(Page{3});
    EXPECT_FALSE(frame.is_empty());
    EXPECT_FALSE(frame.is_pinned());
    EXPECT_FALSE(frame.is_dirty());
    EXPECT_TRUE(frame.is_evictable());
    EXPECT_EQ(frame.get_page().id(), 3U);
    EXPECT_THROW((void)frame.get_mutable_page(), std::logic_error);
    EXPECT_THROW(frame.load_page(Page{4}), std::logic_error);
}

TEST(FrameTest, PinnedFrameIsNotEvictable) {
    Frame frame;
    frame.load_page(Page{1});
    frame.pin();
    frame.pin();
    EXPECT_TRUE(frame.is_pinned());
    EXPECT_FALSE(frame.is_evictable());
    EXPECT_NO_THROW((void)frame.get_mutable_page());

    frame.unpin(false);
    EXPECT_FALSE(frame.is_evictable());
    frame.unpin(false);
    EXPECT_TRUE(frame.is_evictable());
    EXPECT_THROW(frame.unpin(false), std::logic_error);
}

TEST(FrameTest, DirtyStateIsMonotonicUntilMarkedClean) {
    Frame frame;
    frame.load_page(Page{1});
    frame.pin();
    frame.unpin(true);
    EXPECT_TRUE(frame.is_dirty());
    frame.pin();
    frame.unpin(false);
    EXPECT_TRUE(frame.is_dirty());
    frame.mark_clean();
    EXPECT_FALSE(frame.is_dirty());
}

} // namespace
