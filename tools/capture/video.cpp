#include "video.hpp"

#include "failure.hpp"

#include <cerrno>
#include <spawn.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace wind::capture {
namespace {
[[noreturn]] void error() {
  throw Failure{{5, "VIDEO_FAILED", "FFmpeg pipe failed. Check libx264 and output path.", {}, {}}};
}
} // namespace

void Video::open(const std::filesystem::path& path, std::uint32_t rows, unsigned fps) {
  const auto size = std::to_string(rows * 16 / 9) + "x" + std::to_string(rows);
  std::vector<std::string> command{"ffmpeg",
                                   "-nostdin",
                                   "-n",
                                   "-v",
                                   "error",
                                   "-hwaccel",
                                   "none",
                                   "-f",
                                   "rawvideo",
                                   "-pix_fmt",
                                   "rgba",
                                   "-video_size",
                                   size,
                                   "-framerate",
                                   std::to_string(fps),
                                   "-i",
                                   "pipe:0",
                                   "-an",
                                   "-c:v",
                                   "libx264",
                                   "-preset",
                                   "fast",
                                   "-crf",
                                   "16",
                                   "-pix_fmt",
                                   "yuv420p",
                                   "-movflags",
                                   "+faststart",
                                   std::filesystem::absolute(path).string()};
  if (fps == 60) {
    command.insert(command.end() - 1,
                   {"-vf", "scale=out_color_matrix=bt709:out_range=tv", "-color_range", "tv",
                    "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709"});
  }
  std::vector<char*> argv;
  argv.reserve(command.size() + 1);
  for (auto& arg : command) {
    argv.push_back(arg.data());
  }
  argv.push_back(nullptr);
  int sockets[2]{};
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) != 0) {
    error();
  }
  posix_spawn_file_actions_t actions{};
  int result = posix_spawn_file_actions_init(&actions);
  if (!result) {
    result = posix_spawn_file_actions_adddup2(&actions, sockets[1], STDIN_FILENO);
    if (!result) {
      result = posix_spawnp(&pid_, argv.front(), &actions, nullptr, argv.data(), environ);
    }
    posix_spawn_file_actions_destroy(&actions);
  }
  close(sockets[1]);
  if (result) {
    close(sockets[0]);
    error();
  }
  pipe_ = sockets[0];
}

void Video::frame(std::span<const std::uint32_t> pixels) const {
  auto bytes = std::as_bytes(pixels);
  while (pipe_ >= 0 && !bytes.empty()) {
    const auto count = send(pipe_, bytes.data(), bytes.size(), MSG_NOSIGNAL);
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      error();
    }
    bytes = bytes.subspan(static_cast<std::size_t>(count));
  }
}

bool Video::close_encoder() noexcept {
  if (pipe_ < 0) {
    return true;
  }
  close(pipe_);
  pipe_ = -1;
  int status = 0;
  pid_t child{};
  do {
    child = waitpid(pid_, &status, 0);
  } while (child < 0 && errno == EINTR);
  return child == pid_ && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void Video::finish() {
  if (!close_encoder()) {
    error();
  }
}

Video::~Video() {
  (void)close_encoder();
}
} // namespace wind::capture
