#include "opengate/posix/file_block_store.h"

#include <cerrno>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "opengate/json.h"

namespace opengate::posix {
namespace {

constexpr char kMarker[4] = {'O', 'G', 'B', '1'};
constexpr char kLockName[] = "/lock";
constexpr char kOwnerName[] = "/owner.json";
constexpr std::size_t kOwnerMaxBytes = 1024;

bool write_all(int fd, const std::uint8_t* data, std::size_t size) {
  std::size_t done = 0;
  while (done < size) {
    const ssize_t count = ::write(fd, data + done, size - done);
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    done += static_cast<std::size_t>(count);
  }
  return true;
}

// Reads up to `capacity` bytes. Returns the count, or -1 on a read error.
ssize_t read_up_to(int fd, std::uint8_t* out, std::size_t capacity) {
  std::size_t done = 0;
  while (done < capacity) {
    const ssize_t count = ::read(fd, out + done, capacity - done);
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      return -1;
    }
    if (count == 0) {
      break;
    }
    done += static_cast<std::size_t>(count);
  }
  return static_cast<ssize_t>(done);
}

bool sync_directory(const std::string& directory) {
  const int fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  const bool ok = ::fsync(fd) == 0;
  const int saved = errno;
  ::close(fd);
  errno = saved;
  return ok;
}

// Writes `path` completely through a temporary file and a rename.
bool write_file_atomically(const std::string& directory, const std::string& path,
                           const std::string& temporary, const std::uint8_t* data,
                           std::size_t size) {
  const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) {
    return false;
  }
  bool ok = write_all(fd, data, size) && ::fsync(fd) == 0;
  int saved = errno;
  if (::close(fd) != 0 && ok) {
    ok = false;
    saved = errno;
  }
  if (ok && ::rename(temporary.c_str(), path.c_str()) != 0) {
    ok = false;
    saved = errno;
  }
  if (!ok) {
    ::unlink(temporary.c_str());
    errno = saved;
    return false;
  }
  // The rename itself must survive a power failure too.
  return sync_directory(directory);
}

std::string owner_document(std::string_view area, std::string_view node_id) {
  Json object = Json::object();
  object["area"] = std::string(area);
  object["node_id"] = std::string(node_id);
  return to_compact_json(object) + "\n";
}

}  // namespace

FileBlockStore::FileBlockStore(std::string directory) : directory_(std::move(directory)) {
  while (directory_.size() > 1 && directory_.back() == '/') {
    directory_.pop_back();
  }
}

FileBlockStore::~FileBlockStore() {
  if (lock_fd_ >= 0) {
    ::close(lock_fd_);  // releases the lock
  }
}

FileBlockStore::OpenResult FileBlockStore::open(std::string_view area, std::string_view node_id) {
  if (lock_fd_ >= 0) {
    return OpenResult::Ok;
  }
  last_errno_ = 0;
  if (::mkdir(directory_.c_str(), 0700) != 0 && errno != EEXIST) {
    last_errno_ = errno;
    return OpenResult::DirectoryFailed;
  }
  const std::string lock_path = directory_ + kLockName;
  const int fd = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0) {
    last_errno_ = errno;
    return OpenResult::DirectoryFailed;
  }
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    last_errno_ = errno;
    ::close(fd);
    return last_errno_ == EWOULDBLOCK ? OpenResult::Locked : OpenResult::DirectoryFailed;
  }

  // Who the blocks in this directory belong to.
  const std::string owner_path = directory_ + kOwnerName;
  const std::string expected = owner_document(area, node_id);
  const int owner_fd = ::open(owner_path.c_str(), O_RDONLY | O_CLOEXEC);
  if (owner_fd >= 0) {
    std::uint8_t buffer[kOwnerMaxBytes + 1];
    const ssize_t count = read_up_to(owner_fd, buffer, sizeof(buffer));
    const int saved = errno;
    ::close(owner_fd);
    if (count < 0) {
      last_errno_ = saved;
      ::close(fd);
      return OpenResult::DirectoryFailed;
    }
    const std::string_view found(reinterpret_cast<const char*>(buffer),
                                 static_cast<std::size_t>(count));
    if (found != expected) {
      ::close(fd);
      return OpenResult::WrongOwner;
    }
  } else if (errno == ENOENT) {
    if (!write_file_atomically(directory_, owner_path, owner_path + ".tmp",
                               reinterpret_cast<const std::uint8_t*>(expected.data()),
                               expected.size())) {
      last_errno_ = errno;
      ::close(fd);
      return OpenResult::DirectoryFailed;
    }
  } else {
    last_errno_ = errno;
    ::close(fd);
    return OpenResult::DirectoryFailed;
  }

  lock_fd_ = fd;
  return OpenResult::Ok;
}

std::string FileBlockStore::block_path(const std::string& directory, std::size_t index) {
  char name[32];
  std::snprintf(name, sizeof(name), "/block-%02u.bin", static_cast<unsigned>(index));
  return directory + name;
}

BlockStore::LoadResult FileBlockStore::read_block_file(const std::string& path, BlockBytes& out) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return errno == ENOENT ? LoadResult::NotProvisioned : LoadResult::Unreadable;
  }
  // One byte more than a block file, to notice a file that is too long.
  std::uint8_t buffer[kBlockFileSize + 1];
  const ssize_t count = read_up_to(fd, buffer, sizeof(buffer));
  const int saved = errno;
  ::close(fd);
  if (count < 0) {
    errno = saved;
    return LoadResult::Unreadable;
  }
  if (static_cast<std::size_t>(count) != kBlockFileSize ||
      std::memcmp(buffer, kMarker, sizeof(kMarker)) != 0) {
    return LoadResult::Corrupt;
  }
  BlockBytes bytes;
  std::memcpy(bytes.data(), buffer + sizeof(kMarker), bytes.size());
  const std::uint8_t* stored = buffer + sizeof(kMarker) + kBlockSizeBytes;
  const std::uint32_t stored_crc =
      (static_cast<std::uint32_t>(stored[0]) << 24) | (static_cast<std::uint32_t>(stored[1]) << 16) |
      (static_cast<std::uint32_t>(stored[2]) << 8) | static_cast<std::uint32_t>(stored[3]);
  if (stored_crc != block_crc32(bytes)) {
    return LoadResult::Corrupt;
  }
  out = bytes;
  return LoadResult::Loaded;
}

BlockStore::LoadResult FileBlockStore::load(std::size_t index, BlockBytes& out) {
  if (lock_fd_ < 0 || index >= kBlockCount) {
    return LoadResult::Unreadable;
  }
  const LoadResult result = read_block_file(block_path(directory_, index), out);
  if (result == LoadResult::Unreadable) {
    last_errno_ = errno;
  }
  return result;
}

bool FileBlockStore::store(std::size_t index, const BlockBytes& bytes) {
  if (lock_fd_ < 0 || index >= kBlockCount) {
    last_errno_ = EBADF;
    return false;
  }
  std::uint8_t buffer[kBlockFileSize];
  std::memcpy(buffer, kMarker, sizeof(kMarker));
  std::memcpy(buffer + sizeof(kMarker), bytes.data(), bytes.size());
  const std::uint32_t crc = block_crc32(bytes);
  std::uint8_t* tail = buffer + sizeof(kMarker) + kBlockSizeBytes;
  tail[0] = static_cast<std::uint8_t>(crc >> 24);
  tail[1] = static_cast<std::uint8_t>(crc >> 16);
  tail[2] = static_cast<std::uint8_t>(crc >> 8);
  tail[3] = static_cast<std::uint8_t>(crc);

  const std::string path = block_path(directory_, index);
  std::string temporary = path;
  temporary.replace(temporary.size() - 3, 3, "tmp");
  if (!write_file_atomically(directory_, path, temporary, buffer, sizeof(buffer))) {
    last_errno_ = errno;
    return false;
  }
  return true;
}

}  // namespace opengate::posix
