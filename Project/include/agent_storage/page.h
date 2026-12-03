#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace agent_storage {

using PageId = std::uint64_t;

inline constexpr std::size_t kPageSize = 4096;
inline constexpr std::size_t kHeaderSize = 16;
inline constexpr std::size_t kPageDataSize = kPageSize - kHeaderSize;
inline constexpr std::uint16_t kPageFormatVersion = 1;
inline constexpr std::uint32_t kPageMagic = 0x50414745; // "PAGE" in big-endian bytes

struct PageHeader {
    std::uint32_t magic_number;
    std::uint16_t format_version;
    std::uint16_t header_size;
    PageId page_id;
};

class Page {
public:
    explicit Page(PageId page_id);

    [[nodiscard]] PageId id() const noexcept;

    // Offsets refer to the data area, not the serialized header.
    // Both methods either copy the full span or throw std::out_of_range.
    void read(std::size_t offset, std::span<std::byte> destination) const;
    void write(std::size_t offset, std::span<const std::byte> source);

    [[nodiscard]] std::array<std::byte, kPageSize> serialize() const;
    [[nodiscard]] static Page deserialize(std::span<const std::byte> bytes);

private:
    PageHeader header_{};
    std::array<std::byte, kPageDataSize> data_{};
};

} // namespace agent_storage
