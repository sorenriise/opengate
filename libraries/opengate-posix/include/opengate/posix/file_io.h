// Whole-file reads for the native services and host tests.
#ifndef OPENGATE_POSIX_FILE_IO_H
#define OPENGATE_POSIX_FILE_IO_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace opengate::posix {

// Reads the whole file as bytes. Returns nullopt if it cannot be opened or
// read, or if it is larger than `max_bytes` (a bound so that a wrong path
// cannot exhaust memory).
std::optional<std::vector<std::uint8_t>> read_file(const std::string& path,
                                                   std::size_t max_bytes = 1024 * 1024);

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_FILE_IO_H
