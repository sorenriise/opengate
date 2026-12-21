// Append-only JSON Lines file for the stub Logger (REQ-ARCHIVE-NODE §4).
#ifndef OPENGATE_POSIX_JSONL_WRITER_H
#define OPENGATE_POSIX_JSONL_WRITER_H

#include <cstdint>
#include <string>
#include <string_view>

namespace opengate::posix {

// One writer per file: the open file is locked (advisory flock), so a second
// writer fails to open it.
//
// Nothing is buffered between calls. A record that cannot be written is
// reported to the caller and forgotten; the file is reopened on the next
// append. An unterminated last record, left by a crash or a partial write, is
// removed before anything is appended; complete records are never changed.
class JsonlWriter {
 public:
  enum class Result {
    Ok,
    OpenFailed,   // cannot open, create or lock the file, or repair its tail
    WriteFailed,  // the record was not (completely) written
  };

  explicit JsonlWriter(std::string path);
  ~JsonlWriter();

  JsonlWriter(const JsonlWriter&) = delete;
  JsonlWriter& operator=(const JsonlWriter&) = delete;

  // Appends `record` and a newline. `record` must not contain a newline.
  Result append(std::string_view record);

  // Opens the file now (it is otherwise opened by the first append).
  Result open();
  void close();

  // errno of the most recent failure, 0 if none.
  int last_errno() const { return last_errno_; }
  std::uint64_t records_written() const { return records_written_; }
  // Bytes of unterminated tail removed since this object was created.
  std::uint64_t tail_bytes_removed() const { return tail_bytes_removed_; }

 private:
  bool repair_tail();

  std::string path_;
  int fd_ = -1;
  int last_errno_ = 0;
  std::uint64_t records_written_ = 0;
  std::uint64_t tail_bytes_removed_ = 0;
};

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_JSONL_WRITER_H
