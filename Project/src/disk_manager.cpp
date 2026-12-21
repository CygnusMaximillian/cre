#include <cstdint>
#include <cstddef>
#include "../include/agent_storage/disk_manager.h"
#include "agent_storage/page.h"
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <cerrno>
#include <stdexcept>
#include <system_error>
#include <limits.h>

namespace agent_storage {
    DiskManager::DiskManager(const std::filesystem::path& path){
        const int descriptor = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600 );

        if (descriptor == -1) {
            throw std::system_error(errno, std::generic_category(),"Could not open seekable file");
        }

        struct stat file_info{};

        if(::fstat(descriptor, &file_info) == -1) {
            const int error = errno;
            ::close(descriptor);
            throw std::system_error(error, std::generic_category(), "Could not get file information");
        }

        if(!S_ISREG(file_info.st_mode)){
            ::close(descriptor);
            throw std::runtime_error("Database file path is not a regular file");
        }

        if(file_info.st_size < 0 || file_info.st_size % static_cast<off_t>(kPageSize) != 0) {
            ::close(descriptor);
            throw std::runtime_error("Database file size is not a multiple of page size");
        }

        fd_ = descriptor;
        page_count_ = static_cast<std::uint64_t>(file_info.st_size / kPageSize);
    }

    std::uint64_t DiskManager::page_count() const noexcept {
        return page_count_;
    }

    void DiskManager::flush() {
        if (fd_ == -1) {
            throw std::logic_error("Cannot flush a closed disk manager");
        }
        if(::fsync(fd_) == -1) {
            throw std::system_error(errno, std::generic_category(), "Could not flush file to disk");
        }
    }

    void DiskManager::close() {
        if (fd_ == -1) {
            return;
        }

        // Keep the file open if syncing fails so the caller can handle or retry it.
        flush();
        const int descriptor = fd_;
        fd_ = -1;
        if (::close(descriptor) == -1) {
            throw std::system_error(errno, std::generic_category(),
                                    "Could not close file descriptor");
        }
    }

    DiskManager::~DiskManager(){
        if(fd_ != -1){
            ::close(fd_);
            fd_ = -1;
        }
    }

    std::uint64_t DiskManager::allocate_page(){
        if (fd_ == -1) {
            throw std::logic_error("Cannot allocate a page on a closed disk manager");
        }

        const std::uint64_t new_page_id = page_count_;
        const auto max_file_size =
            static_cast<std::uint64_t>(std::numeric_limits<off_t>::max());
        if (max_file_size < kPageSize ||
            new_page_id > (max_file_size - kPageSize) / kPageSize) {
            throw std::overflow_error("The page Id exceeds max page Id");
        }

        const off_t offset = static_cast<off_t>(new_page_id * kPageSize);
        const Page new_page(new_page_id);
        const auto bytes = new_page.serialize();

        std::size_t written = 0;
        while (written < bytes.size()) {
            const ssize_t result = ::pwrite(
                fd_, bytes.data() + written, bytes.size() - written,
                offset + static_cast<off_t>(written));

            if (result > 0) {
                written += static_cast<std::size_t>(result);
                continue;
            }
            if (result == -1 && errno == EINTR) {
                continue;
            }

            const int write_error = result == -1 ? errno : 0;
            while (::ftruncate(fd_, offset) == -1) {
                if (errno == EINTR) {
                    continue;
                }
                const int rollback_error = errno;
                throw std::system_error(
                    rollback_error, std::generic_category(),
                    "Could not restore database file after failed page allocation");
            }

            if (write_error != 0) {
                throw std::system_error(write_error, std::generic_category(),
                                        "Could not write new page");
            }
            throw std::runtime_error("Could not write new page: no progress");
        }

        ++page_count_;
        return new_page_id;
    }

    Page DiskManager::read_page(std::uint64_t page_id) const {
        if (fd_ == -1 ) {
            throw std::logic_error("Cannot read a page from a closed disk manager");
        }

        if(page_id >= page_count_) {
            throw std::out_of_range("Page Id is out of range");
        }

        const off_t offset = static_cast<off_t>(page_id * kPageSize);
        std::array<std::byte, kPageSize> bytes{};

        std::size_t bytes_read = 0;
        while (bytes_read < bytes.size()) {
            const ssize_t result = ::pread(
                fd_, bytes.data() + bytes_read, bytes.size() - bytes_read,
                offset + static_cast<off_t>(bytes_read));

            if (result > 0) {
                bytes_read += static_cast<std::size_t>(result);
                continue;
            }
            if (result == -1 && errno == EINTR) {
                continue;
            }
            if (result == -1) {
                throw std::system_error(errno, std::generic_category(),
                                        "Could not read page");
            }
            throw std::runtime_error("Could not read page: unexpected end of file");
        }

        Page page = Page::deserialize(bytes);
        if (page.id() != page_id) {
            throw std::runtime_error("Page ID in file does not match requested page ID");
        }
        return page;
    }

    void DiskManager::write_page(const Page& page) {
        if (fd_ == -1) {
            throw std::logic_error("Cannot write a page to a closed disk manager");
        }

        if (page.id() >= page_count_) {
            throw std::out_of_range("Page ID is out of range");
        }

        const off_t offset = static_cast<off_t>(page.id() * kPageSize);
        const auto bytes = page.serialize();

        std::size_t written = 0;
        while (written < bytes.size()) {
            const ssize_t result = ::pwrite(
                fd_, bytes.data() + written, bytes.size() - written,
                offset + static_cast<off_t>(written));

            if (result > 0) {
                written += static_cast<std::size_t>(result);
                continue;
            }
            if (result == -1 && errno == EINTR) {
                continue;
            }
            if (result == -1) {
                throw std::system_error(errno, std::generic_category(),
                                        "Could not write page");
            }
            throw std::runtime_error("Could not write page: no progress");
        }
    }
}
