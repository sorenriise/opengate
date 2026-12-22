// The Validator's local credential table: 50 blocks of 200 bytes, each
// installed and persisted independently (REQ-KEYCODE-VALIDATOR §3.2).
#ifndef OPENGATE_CREDENTIAL_TABLE_H
#define OPENGATE_CREDENTIAL_TABLE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "opengate/credential.h"
#include "opengate/credential_messages.h"

namespace opengate {

// Nonvolatile storage for installed blocks. The Pi implementation is
// posix::FileBlockStore; tests use an in-memory one.
class BlockStore {
 public:
  enum class LoadResult {
    NotProvisioned,  // nothing was ever stored at this index: normal
    Loaded,          // `out` holds the last committed bytes, integrity checked
    Corrupt,         // something is stored, but it fails its integrity check
    Unreadable,      // the storage could not be read
  };

  virtual ~BlockStore() = default;

  virtual LoadResult load(std::size_t index, BlockBytes& out) = 0;

  // Commits all 200 bytes with their integrity checksum, atomically: after a
  // power failure the index holds the complete old or the complete new block,
  // or nothing readable. False when the bytes were not committed.
  virtual bool store(std::size_t index, const BlockBytes& bytes) = 0;
};

// Why a previously provisioned block is unavailable and treated as empty.
enum class BlockFault {
  None,
  Unreadable,
  Corrupt,
  MalformedEntry,  // stored intact, but holds a word that is not a valid entry
};

const char* block_fault_name(BlockFault fault);

class CredentialTable {
 public:
  // `store` must outlive the table.
  explicit CredentialTable(BlockStore& store);

  struct Recovery {
    std::size_t restored = 0;  // blocks loaded from storage
    std::size_t faults = 0;    // blocks that were stored but are unavailable
  };

  // Restores every index from storage. Missing, unreadable, corrupt or
  // malformed blocks become 200 zero bytes. Until this has run, nothing can
  // be installed and no code matches.
  Recovery recover();
  bool recovered() const { return recovered_; }
  // What the most recent recover() found.
  const Recovery& recovery() const { return recovery_; }
  // The storage fault found at `index` by recover(); cleared when a block is
  // committed there.
  BlockFault fault(std::size_t index) const { return faults_[index]; }

  enum class InstallResult {
    Installed,      // committed to storage, then made active
    Unchanged,      // equal to the active block: nothing to do
    PersistFailed,  // storage refused; the previous block stays active
    Malformed,      // bad index or a malformed entry; nothing changed
    NotRecovered,
  };

  // Replaces block `index`. An all-zero block is a normal replacement that
  // clears the index. Equal bytes are a no-op that does not touch storage,
  // except at an index whose stored copy was found faulty: there the bytes
  // are committed once so that storage holds the active block again.
  InstallResult install(std::size_t index, const BlockBytes& bytes);

  const BlockBytes& block(std::size_t index) const { return blocks_[index]; }
  // Digests of the active blocks, computed here from the active bytes and
  // updated only when those bytes change.
  const InventoryDigests& digests() const { return digests_; }
  // Counts actual changes of active bytes.
  std::uint64_t revision() const { return revision_; }

  struct Match {
    std::size_t block_index = 0;
    std::size_t slot = 0;
    std::uint16_t entry_meta = 0;
  };

  // The first entry holding `code`: lowest block index, then lowest slot.
  // nullopt when there is none or the table has not been recovered.
  std::optional<Match> find(CodeValue code) const;

 private:
  BlockStore& store_;
  bool recovered_ = false;
  Recovery recovery_;
  std::array<BlockBytes, kBlockCount> blocks_{};
  InventoryDigests digests_{};
  std::array<BlockFault, kBlockCount> faults_{};
  std::uint64_t revision_ = 0;
};

}  // namespace opengate

#endif  // OPENGATE_CREDENTIAL_TABLE_H
