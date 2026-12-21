#include "opengate/credential_table.h"

namespace opengate {

const char* block_fault_name(BlockFault fault) {
  switch (fault) {
    case BlockFault::None:
      return "none";
    case BlockFault::Unreadable:
      return "unreadable";
    case BlockFault::Corrupt:
      return "corrupt";
    case BlockFault::MalformedEntry:
      return "malformed_entry";
  }
  return "unknown";
}

CredentialTable::CredentialTable(BlockStore& store) : store_(store) {
  digests_.fill(empty_block_digest());
  faults_.fill(BlockFault::None);
}

CredentialTable::Recovery CredentialTable::recover() {
  Recovery recovery;
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    BlockBytes bytes{};
    BlockFault fault = BlockFault::None;
    bool loaded = false;
    switch (store_.load(index, bytes)) {
      case BlockStore::LoadResult::NotProvisioned:
        break;
      case BlockStore::LoadResult::Loaded:
        if (first_malformed_slot(bytes)) {
          fault = BlockFault::MalformedEntry;
        } else {
          loaded = true;
        }
        break;
      case BlockStore::LoadResult::Corrupt:
        fault = BlockFault::Corrupt;
        break;
      case BlockStore::LoadResult::Unreadable:
        fault = BlockFault::Unreadable;
        break;
    }
    if (!loaded) {
      bytes.fill(0);  // whatever a failed load left behind is never used
    }
    blocks_[index] = bytes;
    digests_[index] = loaded ? block_digest(bytes) : empty_block_digest();
    faults_[index] = fault;
    recovery.restored += loaded ? 1u : 0u;
    recovery.faults += fault != BlockFault::None ? 1u : 0u;
  }
  recovered_ = true;
  recovery_ = recovery;
  return recovery;
}

CredentialTable::InstallResult CredentialTable::install(std::size_t index,
                                                        const BlockBytes& bytes) {
  if (!recovered_) {
    return InstallResult::NotRecovered;
  }
  if (index >= kBlockCount || first_malformed_slot(bytes)) {
    return InstallResult::Malformed;
  }
  const bool same = bytes == blocks_[index];
  if (same && faults_[index] == BlockFault::None) {
    return InstallResult::Unchanged;
  }
  if (!store_.store(index, bytes)) {
    return InstallResult::PersistFailed;
  }
  faults_[index] = BlockFault::None;
  if (same) {
    return InstallResult::Unchanged;
  }
  // Committed first, active second. The service is single-threaded, so a
  // lookup sees the whole previous block or the whole new one.
  blocks_[index] = bytes;
  digests_[index] = block_digest(bytes);
  ++revision_;
  return InstallResult::Installed;
}

std::optional<CredentialTable::Match> CredentialTable::find(CodeValue code) const {
  if (!recovered_) {
    return std::nullopt;
  }
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    if (const std::optional<BlockMatch> match = find_code_in_block(blocks_[index], code)) {
      return Match{index, match->slot, match->entry_meta};
    }
  }
  return std::nullopt;
}

}  // namespace opengate
