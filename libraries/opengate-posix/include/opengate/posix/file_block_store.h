// The Validator's durable block storage: one small file per provisioned block
// in the configured data directory (REQ-KEYCODE-VALIDATOR §3.2,
// REQ-NODE-CONFIGURATION §3.3).
//
// File `block-NN.bin` (NN = 00-49), 208 bytes:
//   bytes   0-3    "OGB1"
//   bytes   4-203  the 200 raw block bytes
//   bytes 204-207  CRC-32/ISO-HDLC of those 200 bytes, most significant first
//
// A block is replaced by writing `block-NN.tmp`, syncing it, renaming it over
// the old file and syncing the directory. After a power failure the index
// therefore holds the complete old file or the complete new one; anything
// else fails the size, marker or checksum test and is reported as corrupt.
#ifndef OPENGATE_POSIX_FILE_BLOCK_STORE_H
#define OPENGATE_POSIX_FILE_BLOCK_STORE_H

#include <cstddef>
#include <string>
#include <string_view>

#include "opengate/credential_table.h"

namespace opengate::posix {

inline constexpr std::size_t kBlockFileSize = 4 + kBlockSizeBytes + 4;

class FileBlockStore final : public BlockStore {
 public:
  enum class OpenResult {
    Ok,
    DirectoryFailed,  // the directory cannot be created or used
    Locked,           // another process is using this data directory
    WrongOwner,       // the directory holds another area's or Validator's blocks
  };

  explicit FileBlockStore(std::string directory);
  ~FileBlockStore() override;

  FileBlockStore(const FileBlockStore&) = delete;
  FileBlockStore& operator=(const FileBlockStore&) = delete;

  // Prepares the directory for the Validator `node_id` of `area`: creates it
  // (last path component only, mode 0700) when missing, takes an exclusive
  // lock on it, and records or checks its owner. The owner file stops blocks
  // persisted for one area or Validator from being used by another after a
  // configuration change; nothing is deleted or copied.
  OpenResult open(std::string_view area, std::string_view node_id);
  bool is_open() const { return lock_fd_ >= 0; }

  LoadResult load(std::size_t index, BlockBytes& out) override;
  bool store(std::size_t index, const BlockBytes& bytes) override;

  // errno of the most recent failure, 0 if none.
  int last_errno() const { return last_errno_; }
  const std::string& directory() const { return directory_; }

  // "<directory>/block-NN.bin"
  static std::string block_path(const std::string& directory, std::size_t index);
  // Reads and checks one block file without a store or its lock.
  static LoadResult read_block_file(const std::string& path, BlockBytes& out);

 private:
  std::string directory_;
  int lock_fd_ = -1;
  int last_errno_ = 0;
};

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_FILE_BLOCK_STORE_H
