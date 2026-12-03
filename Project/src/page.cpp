#include "agent_storage/page.h"

#include <algorithm>
#include <stdexcept>

namespace agent_storage {
namespace {

void put_u16(std::span<std::byte> bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::byte>(value >> 8);
    bytes[offset + 1] = static_cast<std::byte>(value);
}

void put_u32(std::span<std::byte> bytes, std::size_t offset, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[offset + i] = static_cast<std::byte>(value >> (8 * (3 - i)));
    }
}

void put_u64(std::span<std::byte> bytes, std::size_t offset, std::uint64_t value) {
    for (std::size_t i = 0; i < 8; ++i) {
        bytes[offset + i] = static_cast<std::byte>(value >> (8 * (7 - i)));
    }
}

std::uint16_t get_u16(std::span<const std::byte> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        (std::to_integer<std::uint16_t>(bytes[offset]) << 8) |
        std::to_integer<std::uint16_t>(bytes[offset + 1]));
}

std::uint32_t get_u32(std::span<const std::byte> bytes, std::size_t offset) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        value = (value << 8) | std::to_integer<std::uint32_t>(bytes[offset + i]);
    }
    return value;
}

std::uint64_t get_u64(std::span<const std::byte> bytes, std::size_t offset) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        value = (value << 8) | std::to_integer<std::uint64_t>(bytes[offset + i]);
    }
    return value;
}

void check_bounds(std::size_t offset, std::size_t length) {
    if (offset > kPageDataSize || length > kPageDataSize - offset) {
        throw std::out_of_range("Page access is out of bounds");
    }
}

} // namespace

Page::Page(PageId page_id)
    : header_{kPageMagic, kPageFormatVersion, static_cast<std::uint16_t>(kHeaderSize), page_id} {}

PageId Page::id() const noexcept {
    return header_.page_id;
}

void Page::read(std::size_t offset, std::span<std::byte> destination) const {
    check_bounds(offset, destination.size());
    std::copy_n(data_.begin() + offset, destination.size(), destination.begin());
}

void Page::write(std::size_t offset, std::span<const std::byte> source) {
    check_bounds(offset, source.size());
    std::copy(source.begin(), source.end(), data_.begin() + offset);
}

std::array<std::byte, kPageSize> Page::serialize() const {
    std::array<std::byte, kPageSize> bytes{};
    put_u32(bytes, 0, header_.magic_number);
    put_u16(bytes, 4, header_.format_version);
    put_u16(bytes, 6, header_.header_size);
    put_u64(bytes, 8, header_.page_id);
    std::copy(data_.begin(), data_.end(), bytes.begin() + kHeaderSize);
    return bytes;
}

Page Page::deserialize(std::span<const std::byte> bytes) {
    if (bytes.size() != kPageSize) {
        throw std::invalid_argument("Serialized page must be exactly 4096 bytes");
    }
    if (get_u32(bytes, 0) != kPageMagic ||
        get_u16(bytes, 4) != kPageFormatVersion ||
        get_u16(bytes, 6) != kHeaderSize) {
        throw std::invalid_argument("Invalid page header");
    }

    Page page{get_u64(bytes, 8)};
    std::copy(bytes.begin() + kHeaderSize, bytes.end(), page.data_.begin());
    return page;
}

} // namespace agent_storage
