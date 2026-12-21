// A temporary directory that is removed with the object.
#ifndef OPENGATE_TESTS_TEMP_DIR_H
#define OPENGATE_TESTS_TEMP_DIR_H

#include <string>
#include <vector>

namespace opengate::testing {

class TempDir {
 public:
  TempDir();   // aborts the test program if the directory cannot be created
  ~TempDir();  // removes the directory and everything in it
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  const std::string& path() const { return path_; }
  std::string file(const std::string& name) const { return path_ + "/" + name; }

 private:
  std::string path_;
};

// Whole file as a string; empty when it cannot be read.
std::string read_text_file(const std::string& path);
void write_text_file(const std::string& path, const std::string& content);
// The file's lines without their newline; a final unterminated part counts.
std::vector<std::string> read_lines(const std::string& path);

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_TEMP_DIR_H
