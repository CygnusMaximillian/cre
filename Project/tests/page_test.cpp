#include "agent_storage/page.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>

namespace {

using agent_storage::Page;

TEST(PageTest, ReadWriteAndSerializeRoundTrip) {
    constexpr agent_storage::PageId id = 0x1122334455667788ULL;
    Page original{id};
    std::array<std::byte, agent_storage::kPageDataSize> source{};
    for (std::size_t i = 0; i < source.size(); ++i) {
        source[i] = static_cast<std::byte>(i % 251);
    }
    original.write(0, source);

    const auto bytes = original.serialize();
    EXPECT_EQ(bytes.size(), agent_storage::kPageSize);
    EXPECT_EQ(bytes[0], std::byte{'P'});
    EXPECT_EQ(bytes[1], std::byte{'A'});
    EXPECT_EQ(bytes[2], std::byte{'G'});
    EXPECT_EQ(bytes[3], std::byte{'E'});
    EXPECT_EQ(bytes[4], std::byte{0});
    EXPECT_EQ(bytes[5], std::byte{1});
    EXPECT_EQ(bytes[6], std::byte{0});
    EXPECT_EQ(bytes[7], std::byte{16});
    EXPECT_EQ(bytes[8], std::byte{0x11});
    EXPECT_EQ(bytes[15], std::byte{0x88});

    const Page restored = Page::deserialize(bytes);
    EXPECT_EQ(restored.id(), id);
    EXPECT_EQ(restored.serialize(), bytes);

    std::array<std::byte, agent_storage::kPageDataSize> destination{};
    restored.read(0, destination);
    EXPECT_EQ(destination, source);
}

TEST(PageTest, ReadWriteAtNonzeroOffset) {
    Page page{1};
    const std::array<std::byte, 3> source{std::byte{1}, std::byte{2}, std::byte{3}};
    std::array<std::byte, 3> destination{};

    page.write(10, source);
    page.read(10, destination);
    EXPECT_EQ(destination, source);
}

TEST(PageTest, RejectsOutOfBoundsAccess) {
    Page page{1};
    std::array<std::byte, 2> buffer{};
    const std::span<std::byte> empty{buffer.data(), 0};

    EXPECT_NO_THROW(page.read(agent_storage::kPageDataSize, empty));
    EXPECT_NO_THROW(page.write(agent_storage::kPageDataSize, std::span<const std::byte>{}));
    EXPECT_THROW(page.read(agent_storage::kPageDataSize + 1, empty), std::out_of_range);
    EXPECT_THROW(page.write(agent_storage::kPageDataSize + 1, std::span<const std::byte>{}),
                 std::out_of_range);
    EXPECT_THROW(page.read(agent_storage::kPageDataSize - 1, buffer), std::out_of_range);
    EXPECT_THROW(page.write(agent_storage::kPageDataSize - 1, buffer), std::out_of_range);
    EXPECT_THROW(page.read(std::numeric_limits<std::size_t>::max(), buffer),
                 std::out_of_range);
}

TEST(PageTest, RejectsInvalidSerializedPages) {
    auto bytes = Page{7}.serialize();
    EXPECT_THROW((void)Page::deserialize(std::span{bytes}.first(bytes.size() - 1)),
                 std::invalid_argument);
    std::array<std::byte, agent_storage::kPageSize + 1> oversized{};
    EXPECT_THROW((void)Page::deserialize(oversized), std::invalid_argument);

    bytes[0] = std::byte{0};
    EXPECT_THROW((void)Page::deserialize(bytes), std::invalid_argument);
    bytes = Page{7}.serialize();
    bytes[5] = std::byte{2};
    EXPECT_THROW((void)Page::deserialize(bytes), std::invalid_argument);
    bytes = Page{7}.serialize();
    bytes[7] = std::byte{15};
    EXPECT_THROW((void)Page::deserialize(bytes), std::invalid_argument);
}

} // namespace
