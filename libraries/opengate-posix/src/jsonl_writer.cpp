#include "opengate/posix/jsonl_writer.h"

#include <cerrno>
#include <utility>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace opengate::posix {

JsonlWriter::JsonlWriter(std::string path) : path_(std::move(path)) {}

JsonlWriter::~JsonlWriter() {
  close();
}

void JsonlWriter::close() {
  if (fd_ >= 0) {
    ::close(fd_);  // also releases the lock
    fd_ = -1;
  }
}

JsonlWriter::Result JsonlWriter::open() {
  if (fd_ >= 0) {
    return Result::Ok;
  }
  // Created readable and writable by the service account only.
  const int fd = ::open(path_.c_str(), O_RDWR | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0) {
    last_errno_ = errno;
    return Result::OpenFailed;
  }
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    last_errno_ = errno;
    ::close(fd);
    return Result::OpenFailed;
  }
  fd_ = fd;
  if (!repair_tail()) {
    close();
    return Result::OpenFailed;
  }
  return Result::Ok;
}

// Removes an unterminated final record. Complete records end with '\n'.
bool JsonlWriter::repair_tail() {
  struct stat info {};
  if (::fstat(fd_, &info) != 0) {
    last_errno_ = errno;
    return false;
  }
  off_t end = info.st_size;
  off_t keep = end;  // offset just after the last newline
  char buffer[4096];
  while (keep > 0) {
    const off_t chunk = keep < static_cast<off_t>(sizeof buffer)
                            ? keep
                            : static_cast<off_t>(sizeof buffer);
    const ssize_t got = ::pread(fd_, buffer, static_cast<std::size_t>(chunk), keep - chunk);
    if (got != static_cast<ssize_t>(chunk)) {
      last_errno_ = got < 0 ? errno : EIO;
      return false;
    }
    off_t i = chunk;
    while (i > 0 && buffer[i - 1] != '\n') {
      --i;
    }
    if (i > 0) {
      keep = keep - chunk + i;
      break;
    }
    keep -= chunk;
  }
  if (keep == end) {
    return true;
  }
  if (::ftruncate(fd_, keep) != 0) {
    last_errno_ = errno;
    return false;
  }
  tail_bytes_removed_ += static_cast<std::uint64_t>(end - keep);
  return true;
}

JsonlWriter::Result JsonlWriter::append(std::string_view record) {
  if (const Result opened = open(); opened != Result::Ok) {
    return opened;
  }
  std::string line;
  line.reserve(record.size() + 1);
  line.append(record).push_back('\n');

  std::size_t written = 0;
  while (written < line.size()) {
    const ssize_t n = ::write(fd_, line.data() + written, line.size() - written);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      last_errno_ = n < 0 ? errno : EIO;
      // Part of the record may be on disk. Close; the next append reopens the
      // file and removes the unterminated tail first.
      close();
      return Result::WriteFailed;
    }
    written += static_cast<std::size_t>(n);
  }
  ++records_written_;
  return Result::Ok;
}

}  // namespace opengate::posix
