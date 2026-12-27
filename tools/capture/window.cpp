#include "session.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

namespace wind::capture {
namespace {

void accumulate(render::Metrics& metrics, const render::Metrics& previous) {
  metrics.peak_bytes = std::max(metrics.peak_bytes, previous.peak_bytes);
  metrics.budget_checks += previous.budget_checks;
  metrics.presented_frames += previous.presented_frames;
  metrics.validation_errors += previous.validation_errors;
  metrics.validation_warnings += previous.validation_warnings;
  metrics.sync_errors += previous.sync_errors;
  metrics.validate_sync &= previous.validate_sync;
}

} // namespace

void Session::window_loop(render::Renderer& renderer, std::optional<platform::GpuLock>& lock) {
  Shot frozen;
  std::shared_ptr<const world::Snapshot> visible;
  auto previous = Clock::now();
  double fraction = 0.0;
  for (std::uint64_t frame = 1;; ++frame) {
    const auto prior_count = reload_count;
    const auto before = world->snapshot();
    const auto was_paused = paused;
    reloads.poll(*this, renderer);
    const auto event = editor->poll();
    bool quit = false;
    if (event.action == Action::close) {
      // Scripted captures terminate on their requested frame. A person
      // closing a live window gets a choice before any edits are lost.
      closing = dirty && !config.frames && config.output.empty();
      quit = !closing;
      brush.reset();
    } else if (closing) {
      if (event.action == Action::cancel_close) {
        closing = false;
      } else if (event.action == Action::discard_close) {
        quit = true;
      } else if (event.action == Action::save_close) {
        auto status = draft ? input({Action::play_stop}) : Status{};
        if (status) {
          status = save();
        }
        feedback(status);
        quit = static_cast<bool>(status);
      }
    } else if (event.action == Action::toggle_gpu && !paused) {
      brush.reset();
      sync_ui();
      capture(renderer, selected, true);
      frozen = std::move(shots.back());
      shots.pop_back();
      visible = world->snapshot();
      // Finish the present queue, tear down every device resource (including
      // the ImGui backend), then release the machine-wide lock, in that order.
      require(renderer.shutdown());
      lock.reset();
      paused = true;
      ++pause_count;
      notice.clear();
    } else if (event.action == Action::toggle_gpu) {
      lock.emplace();
      if (!lock->held()) {
        feedback({5, lock->busy() ? "GPU_BUSY" : "LOCK_ERROR", "Could not resume", {}, {}});
        ++busy_resumes;
        lock.reset();
      } else {
        editor->resume();
        const auto old = metrics;
        require(renderer.start(*lock, config.gpu, metrics, &editor->target()));
        accumulate(metrics, old);
        reloads.restore(renderer);
        paused = false;
        ++resume_count;
        frozen = {};
        visible.reset();
        feedback({});
      }
    } else if (event.action != Action::none) {
      notice.clear();
      feedback(input(event));
    }
    if (!quit) {
      poll_channel();
    }
    const auto snapshot = world->snapshot();
    const auto now = Clock::now();
    if (snapshot != before || was_paused != paused) {
      fraction = 0;
    } else if (!paused && !config.tick && !config.freeze && snapshot->playing) {
      fraction += std::chrono::duration<double>(now - previous).count() * 60.0;
      const auto elapsed = static_cast<std::uint32_t>(fraction);
      if (elapsed) {
        require(preview.advance(elapsed));
        motion_tick += elapsed;
        fraction -= elapsed;
      }
    }
    previous = now;
    sync_ui();
    const bool last = quit || frame == config.frames;
    if (paused) {
      require(editor->paused_frame(frozen.image.rgba));
      if (last && !config.output.empty()) {
        if (visible != snapshot) {
          throw Failure{{3, "STALE_VIEW", "Resume before capturing a changed draft", {}, {}}};
        }
        shots.push_back(std::exchange(frozen, {}));
      }
      std::this_thread::sleep_until(now + std::chrono::milliseconds(25));
    } else {
      capture(renderer, selected, last && !config.output.empty());
      if (prior_count != reload_count && prior_count < reload_usage.size()) {
        reload_usage[prior_count] = metrics.vram_used_bytes;
      }
    }
    if (last) {
      return;
    }
  }
}
} // namespace wind::capture
