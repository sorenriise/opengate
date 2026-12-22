// One of the real service programs, started as a child process.
#ifndef OPENGATE_TESTS_SERVICE_PROGRAM_H
#define OPENGATE_TESTS_SERVICE_PROGRAM_H

#include <string>

#include <sys/types.h>

namespace opengate::testing {

class ServiceProgram {
 public:
  // Runs `binary --config <config_path>` with stderr written to `stderr_path`.
  ServiceProgram(const std::string& binary, const std::string& config_path,
                 const std::string& stderr_path);
  ~ServiceProgram();  // kills the program if it is still running
  ServiceProgram(const ServiceProgram&) = delete;
  ServiceProgram& operator=(const ServiceProgram&) = delete;

  // Sends SIGTERM and returns the exit status, or -1.
  int terminate();
  // Kills the program at once, as a crash or power loss would.
  void kill_now();
  // Waits for the program to end by itself and returns its exit status, or -1.
  int wait();

 private:
  pid_t pid_ = -1;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_SERVICE_PROGRAM_H
