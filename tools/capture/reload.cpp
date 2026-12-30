#include "reload.hpp"

#include "scan.hpp"
#include "session.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
constexpr std::uint32_t shader_changed = 2U, scan_changed = 4U, model_changed = 8U;

ShaderResult compile(const fs::path& source) {
  // A private anonymous file transports the complete validated module together
  // with the reflected interface signature. Never form a shell command from a path.
  ShaderResult failure{{2, "SHADER_COMPILE", "No validated Slang generation", {}, {}}, {}};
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
  char script[] = "scripts/editor_shaders.py";
  std::array<char*, 5> command{interpreter, flag, script, file.data(), nullptr};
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
  const auto size = lseek(output.descriptor, 0, SEEK_END);
  if (size <= 0 || size > off_t{16} * 1024 * 1024 || size % 4 != 0) {
    return failure;
  }
  struct Header {
    char name[24];
    char signature[64];
    std::uint32_t bytes;
  };
  static_assert(sizeof(Header) == 92);
  ShaderResult result;
  off_t cursor = 0;
  while (cursor < size) {
    Header header{};
    if (result.modules.size() >= render::ShaderModule::generation_size ||
        pread(output.descriptor, &header, sizeof(header), cursor) != sizeof(header) ||
        header.name[23] != '\0' || header.bytes == 0 || header.bytes % 4 != 0) {
      return failure;
    }
    cursor += sizeof(header);
    if (header.bytes > size - cursor) {
      return failure;
    }
    auto& entry = result.modules.emplace_back();
    entry.entry = header.name;
    entry.signature.assign(header.signature, sizeof(header.signature));
    entry.code.resize(header.bytes / 4);
    if (pread(output.descriptor, entry.code.data(), header.bytes, cursor) != header.bytes) {
      return failure;
    }
    cursor += header.bytes;
  }
  return result;
}

void watch(Session& session, const fs::path& path, std::uint32_t tag) {
  if (!session.watcher.add(path, tag)) {
    throw Failure{{5, "WATCH_ERROR", "Cannot monitor " + path.filename().string(), {}, {}}};
  }
}
} // namespace

void Reloads::start(Session& session) {
  const auto& config = session.config;
  if (!config.watch) {
    return;
  }
  watch(session, config.scene, scene_changed);
  source_ = config.shader.empty() ? fs::path("engine/render_vk/shaders") : config.shader;
  if (!config.shader.empty() && !fs::is_directory(source_)) {
    watch(session, source_, shader_changed);
  } else {
    for (const auto* name : {"srgb",
                             "cliff",
                             "clusters",
                             "cluster_cull",
                             "hiz",
                             "wind_field",
                             "wind_sample",
                             "ground_root",
                             "ground_blend",
                             "view",
                             "sky_hillaire",
                             "shadow_pcf",
                             "pbr_metallic_roughness",
                             "landscape",
                             "gtao",
                             "tonemap_agx",
                             "scene",
                             "composite",
                             "grass",
                             "surface_output",
                             "grass_cull",
                             "grass_instance",
                             "grass_shape",
                             "water",
                             "taa",
                             "gi",
                             "atmosphere",
                             "optics",
                             "scattering",
                             "display"}) {
      watch(session, source_ / (std::string(name) + ".slang"), shader_changed);
    }
  }
  if (!config.shader.empty()) {
    initial_ = std::async(std::launch::async, compile, source_);
  }
  if (!config.asset.empty()) {
    for (const auto* name : {"manifest.json", "model.gltf", "model.bin", "color.png"}) {
      watch(session, config.asset / name, model_changed);
    }
  }
  const auto root = config.gpu.asset_root / "source";
  if (fs::is_directory(root)) {
    for (const auto* name : {"manifest.json", "boulder_01.bin", "boulder_01_4k.gltf"}) {
      watch(session, root / name, scan_changed);
    }
    if (fs::is_directory(root / "textures")) {
      for (const auto* id : {"boulder_01", "stony_dirt_path"}) {
        for (const auto* suffix : {"arm", "diff", "nor_gl"}) {
          watch(session, root / "textures" / (std::string(id) + "_" + suffix + "_4k.jpg"),
                scan_changed);
        }
      }
    }
  }
}

void Reloads::restore(render::Renderer& renderer) const {
  if (!active_.empty()) {
    require(renderer.reload_shaders(active_));
  }
}

void Reloads::poll(Session& session, render::Renderer& renderer) {
  if (!session.config.watch) {
    return;
  }
  const auto changes = session.watcher.changes();
  if (changes & scene_changed) {
    const auto previous = session.design();
    auto status = session.load_scene();
    session.feedback(status, Issue::scene);
    if (!status) {
      ++session.rejected_reloads;
    } else if (session.design() != previous) {
      ++session.reload_count;
      session.notice = "Szene geladen";
    }
  }
  if (changes & model_changed) {
    model_.invalidate();
  }
  if (changes & shader_changed) {
    shader_.invalidate();
  }
  if ((changes & scan_changed) && render::has_scan(*session.design())) {
    scan_.invalidate();
  }
  if (!session.config.asset.empty()) {
    model_.pump([directory = session.config.asset] { return load_asset(directory); },
                [&](ModelResult result) {
                  if (result.status.exit_code == 4) {
                    throw Failure{result.status};
                  }
                  if (result.status) {
                    result.status =
                        render::validate_placements(*session.design(), result.model.get());
                  }
                  session.feedback(result.status, Issue::asset);
                  if (result.status) {
                    if (result.model->manifest_hash != session.model->manifest_hash) {
                      session.model = std::move(result.model);
                      ++session.asset_reloads;
                    }
                    session.notice = "Modell geladen";
                  } else {
                    ++session.asset_rejections;
                  }
                },
                session.paused);
  }
  const auto publish = [&](ShaderResult result) {
    auto& status = result.status;
    if (status) {
      status = renderer.reload_shaders(result.modules);
    }
    if (status.exit_code == 4) {
      throw Failure{status};
    }
    session.feedback(status, Issue::shader);
    if (status) {
      active_ = std::move(result.modules);
      ++session.shader_reloads;
      session.notice = "Shader geladen";
    } else {
      ++session.shader_rejections;
    }
  };
  if (initial_.valid()) {
    // An explicitly selected source governs even a one-frame capture.
    auto first = initial_.get();
    if (!(changes & shader_changed)) {
      publish(std::move(first));
    }
  }
  shader_.pump([source = source_] { return compile(source); }, publish, session.paused);
  scan_.pump([root = session.config.gpu.asset_root] { return assets::verify(root); },
             [&](const world::Status& status) {
               if (status.exit_code == 4) {
                 throw Failure{status};
               }
               session.feedback(status, Issue::scan);
               session.invalid_source = !status;
               if (!status) {
                 ++session.asset_rejections;
               }
             });
}
} // namespace wind::capture
