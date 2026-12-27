#include "reload.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace wind::capture {
namespace {
struct ResultFile {
  int descriptor{-1};
  ~ResultFile() {
    if (descriptor >= 0) {
      close(descriptor);
    }
  }
};
} // namespace

world::Status reload_shader(render::Renderer& renderer, const std::filesystem::path& source) {
  // A private anonymous file transports the complete validated module together
  // with the reflected interface signature. Never form a shell command from a path.
  world::Status failure{2, "SHADER_COMPILE", "No validated composeMain replacement", {}, {}};
  const ResultFile output{open("/tmp", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600)};
  if (output.descriptor < 0) {
    return failure;
  }
  posix_spawn_file_actions_t actions{};
  if (posix_spawn_file_actions_init(&actions) != 0) {
    return failure;
  }
  std::string file = source.string();
  char interpreter[] = "python3";
  char flag[] = "-B";
  char script[] = "scripts/shader.py";
  char reload[] = "--reload";
  std::array<char*, 6> command{interpreter, flag, script, reload, file.data(), nullptr};
  pid_t pid{};
  const bool launched =
      posix_spawn_file_actions_adddup2(&actions, output.descriptor, STDOUT_FILENO) == 0 &&
      posix_spawnp(&pid, interpreter, &actions, nullptr, command.data(), environ) == 0;
  posix_spawn_file_actions_destroy(&actions);
  if (!launched) {
    return failure;
  }
  int status{};
  pid_t child{};
  do {
    child = waitpid(pid, &status, 0);
  } while (child < 0 && errno == EINTR);
  if (child != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    return failure;
  }
  constexpr off_t header = 64;
  const auto size = lseek(output.descriptor, 0, SEEK_END);
  if (size <= header || size > off_t{4} * 1024 * 1024 || size % 4 != 0) {
    return failure;
  }
  std::string signature(header, '\0');
  std::vector<std::uint32_t> code(static_cast<std::size_t>(size - header) / 4);
  if (pread(output.descriptor, signature.data(), header, 0) != header ||
      pread(output.descriptor, code.data(), static_cast<std::size_t>(size - header), header) !=
          size - header) {
    return failure;
  }
  return renderer.reload_composite(code, signature);
}
} // namespace wind::capture
