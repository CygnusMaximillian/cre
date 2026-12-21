#pragma once

#include "../agent_storage/page.h"

#include <cstdint>
#include <filesystem>

namespace agent_storage {

class DiskManager {
 public:
  explicit DiskManager(const std::filesystem::path& path);
  ~DiskManager();

  DiskManager(const DiskManager&) = delete;
  DiskManager& operator=(const DiskManager&) = delete;

  std::uint64_t allocate_page();
  Page read_page(std::uint64_t page_id) const;
  void write_page(const Page& page);
  void flush();
  void close();
  std::uint64_t page_count() const noexcept;

 private:
  int fd_ = -1;
  std::uint64_t page_count_ = 0;
};

}  // namespace agent_storage
