#include "retro_runner.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace kk {

int RetroRunner::RunBlocking(const std::string& rom_path,
                             const std::string& system_id,
                             const std::string& emulator,
                             const std::string& core,
                             std::string* out_error) {
  const std::string runner = "/usr/bin/runemu.sh";
  if (!fs::exists(runner)) {
    if (out_error) *out_error = "Emulator launcher not found: " + runner;
    return -1;
  }
  if (!fs::exists(rom_path)) {
    if (out_error) *out_error = "ROM file not found: " + rom_path;
    return -1;
  }

  std::vector<std::string> args = {
      runner,
      rom_path,
      "-P" + system_id,
      "--core=" + core,
      "--emulator=" + emulator,
      "--controllers=",
  };

  std::fprintf(stderr, "[retro] launching: %s \"%s\" -P%s --core=%s --emulator=%s\n",
               runner.c_str(), rom_path.c_str(), system_id.c_str(),
               core.c_str(), emulator.c_str());
  std::fflush(stderr);

  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);

  pid_t pid = fork();
  if (pid < 0) {
    if (out_error) *out_error = "Failed to fork emulator launcher";
    return -1;
  }
  if (pid == 0) {
    int logfd = open("/tmp/retro-launch.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (logfd >= 0) {
      dup2(logfd, STDOUT_FILENO);
      dup2(logfd, STDERR_FILENO);
      close(logfd);
    }
    execvp(argv[0], argv.data());
    _exit(127);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR) continue;
    return -1;
  }

  int rc = 0;
  if (WIFEXITED(status)) rc = WEXITSTATUS(status);
  else if (WIFSIGNALED(status)) rc = 128 + WTERMSIG(status);
  std::fprintf(stderr, "[retro] emulator exited rc=%d\n", rc);
  std::fflush(stderr);
  return rc;
}

}  // namespace kk
