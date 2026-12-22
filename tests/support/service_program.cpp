#include "service_program.h"

#include <csignal>
#include <cstdio>

#include <sys/wait.h>
#include <unistd.h>

namespace opengate::testing {

ServiceProgram::ServiceProgram(const std::string& binary, const std::string& config_path,
                               const std::string& stderr_path) {
  pid_ = ::fork();
  if (pid_ == 0) {
    if (std::freopen(stderr_path.c_str(), "w", stderr) == nullptr) {
      ::_exit(126);
    }
    ::execl(binary.c_str(), binary.c_str(), "--config", config_path.c_str(),
            static_cast<char*>(nullptr));
    ::_exit(127);
  }
}

ServiceProgram::~ServiceProgram() {
  kill_now();
}

int ServiceProgram::terminate() {
  if (pid_ <= 0) {
    return -1;
  }
  ::kill(pid_, SIGTERM);
  return wait();
}

void ServiceProgram::kill_now() {
  if (pid_ > 0) {
    ::kill(pid_, SIGKILL);
    ::waitpid(pid_, nullptr, 0);
    pid_ = -1;
  }
}

int ServiceProgram::wait() {
  if (pid_ <= 0) {
    return -1;
  }
  int status = 0;
  const pid_t done = ::waitpid(pid_, &status, 0);
  pid_ = -1;
  return done > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

}  // namespace opengate::testing
