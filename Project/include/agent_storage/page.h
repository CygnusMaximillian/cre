#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <algorithm>
#include <stdexcept>

namespace agent_storage {

using PageId = std::uint64_t;

inline constexpr std::size_t kPageSize = 4096;
inline constexpr std::size_t kHeaderSize = 16;
inline constexpr std::size_t kPageDataSize = kPageSize - kHeaderSize;
inline constexpr std::uint16_t kPageFormatVersion = 1;
inline constexpr std::uint32_t kPageMagic = 0x50414745;

struct PageHeader {
  std::uint16_t format_version;
  std::uint16_t header_size;
  std::uint32_t magic_number;
  PageId page_id;
};

class Page {
  PageHeader header{};
  std::array<std::byte, kPageDataSize> data{};

  public:
  explicit Page(PageId page_id){
    header.page_id = page_id;
    header.header_size = kHeaderSize;
    header.format_version = kPageFormatVersion;
    header.magic_number = kPageMagic;
  };

  [[nodiscard]] PageId id() const noexcept { return header.page_id; }

  void read(std::size_t offset, std::span<std::byte> destination) const {
    if(offset > data.size()) throw std::out_of_range("Page access is out of bounds");
    if (destination.size() > data.size() - offset) {
      throw std::out_of_range("Page access is out of bounds");
    }

    std::copy(data.begin() + offset, data.begin() + offset + destination.size(), destination.begin());
  };

  void write(std::size_t offset, std::span<const std::byte> source){
    if(offset > data.size()) throw std::out_of_range("Page access is out of bounds");
    if(source.size() > data.size() - offset) throw std::out_of_range("Page access is out of bounds");

    std::copy(source.begin(), source.end(), data.begin() + offset);
  };

  [[nodiscard]] std::array<std::byte, kPageSize> serialize() const;
  [[nodiscard]] static Page deserialize(std::span<const std::byte> bytes);
};
} // namespace agent_storage
