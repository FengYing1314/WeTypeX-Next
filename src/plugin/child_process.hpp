#pragma once

#include <cerrno>
#include <fcntl.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace wetype {
// 这里启动的子进程由调用方持有 PID 并回收，不继承输入法的终端。
inline pid_t spawnQuietly(std::vector<std::string> args) {
  std::vector<char *> argv;
  for (auto &arg : args)
    argv.push_back(arg.data());
  argv.push_back(nullptr);
  posix_spawn_file_actions_t actions;
  if (posix_spawn_file_actions_init(&actions))
    return -1;
  pid_t pid = -1;
  if (posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null",
                                       O_RDONLY, 0) ||
      posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null",
                                       O_WRONLY, 0) ||
      posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null",
                                       O_WRONLY, 0) ||
      posix_spawn(&pid, argv.front(), &actions, nullptr, argv.data(), environ))
    pid = -1;
  posix_spawn_file_actions_destroy(&actions);
  return pid;
}

inline void terminateChild(pid_t &pid) {
  if (pid <= 0)
    return;
  kill(pid, SIGTERM);
  while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
  }
  pid = -1;
}
} // namespace wetype
