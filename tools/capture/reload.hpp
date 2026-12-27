#pragma once

#include "asset.hpp"

#include <chrono>
#include <filesystem>
#include <future>
#include <utility>
#include <vector>
#include <wind/render/renderer.hpp>

namespace wind::capture {
struct Session;

// Only immutable paths and CPU data cross threads. Collapse subsequent
// inotify events into one rebuild and never publish a superseded result.
template <class Result> class Job final {
public:
  void invalidate() {
    dirty_ = true;
  }
  template <class Build, class Accept> void pump(Build build, Accept accept, bool blocked = false) {
    if (pending_.valid()) {
      if (pending_.wait_for(std::chrono::seconds(0)) != std::future_status::ready || blocked) {
        return;
      }
      auto result = pending_.get();
      if (!dirty_) {
        accept(std::move(result));
      }
    }
    if (std::exchange(dirty_, false)) {
      pending_ = std::async(std::launch::async, std::move(build));
    }
  }

private:
  std::future<Result> pending_;
  bool dirty_{};
};

struct ShaderResult {
  world::Status status;
  std::vector<render::ShaderModule> modules;
};

class Reloads final {
public:
  void start(Session& session);
  void poll(Session& session, render::Renderer& renderer);
  void restore(render::Renderer& renderer) const;

private:
  std::filesystem::path source_;
  std::future<ShaderResult> initial_;
  Job<ShaderResult> shader_;
  Job<world::Status> scan_;
  Job<ModelResult> model_;
  std::vector<render::ShaderModule> active_;
};
} // namespace wind::capture
