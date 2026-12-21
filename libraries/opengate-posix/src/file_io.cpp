#include "opengate/posix/file_io.h"

#include <cstdio>

namespace opengate::posix {

std::optional<std::vector<std::uint8_t>> read_file(const std::string& path,
                                                   std::size_t max_bytes) {
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) {
    return std::nullopt;
  }

  std::vector<std::uint8_t> contents;
  std::uint8_t chunk[4096];
  bool ok = true;
  for (;;) {
    const std::size_t count = std::fread(chunk, 1, sizeof(chunk), file);
    if (count > 0) {
      if (contents.size() + count > max_bytes) {
        ok = false;
        break;
      }
      contents.insert(contents.end(), chunk, chunk + count);
    }
    if (count < sizeof(chunk)) {
      ok = (std::ferror(file) == 0);
      break;
    }
  }
  std::fclose(file);

  if (!ok) {
    return std::nullopt;
  }
  return contents;
}

}  // namespace opengate::posix
