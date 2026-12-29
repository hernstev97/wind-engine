#include "script.hpp"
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

void Session::window_loop(render::Renderer& renderer, std::optional<platform::GpuLock>& lock,
                          Script* script) {
  Shot frozen;
  std::shared_ptr<const world::Snapshot> visible;
  auto previous = Clock::now();
  double fraction = 0.0;
  bool prime = true, submitted = true;
  for (std::uint64_t frame = 1;; ++frame) {
    const auto initial_calls = counter ? counter() : 0;
    const auto prior_count = reload_count;
    const auto before = world->snapshot();
    const auto was_paused = paused;
    reloads.poll(*this, renderer);
    const auto event = script ? script->next(*this) : editor->poll();
    bool quit = false;
    Status outcome;
    if (event.action == Action::close) {
      // Scripted captures terminate on their requested frame. A person
      // closing a live window gets a choice before any edits are lost.
      closing = dirty && !config.frames && (config.output.empty() || script);
      quit = !closing;
      brush.reset();
    } else if (closing) {
      if (event.action == Action::cancel_close) {
        closing = false;
      } else if (event.action == Action::discard_close) {
        quit = true;
      } else if (event.action == Action::save_close) {
        outcome = draft ? input({Action::play_stop}) : Status{};
        if (outcome) {
          outcome = save();
        }
        feedback(outcome);
        quit = static_cast<bool>(outcome);
      }
    } else if (event.action == Action::switch_scene) {
      outcome = switch_scene(event.preset);
      if (outcome) {
        require(renderer.reset_scene());
        prime = true;
        notice.clear();
      }
      feedback(outcome);
    } else if (event.action == Action::toggle_gpu && !paused) {
      brush.reset();
      sync_ui();
      capture(renderer, selected, Capture::freeze, 0.F);
      frozen = std::move(shots.back());
      shots.pop_back();
      visible = visible_scene();
      // Finish the present queue, tear down every device resource (including
      // the ImGui backend), then release the machine-wide lock, in that order.
      require(renderer.shutdown());
      lock.reset();
      held.fill(false);
      preview.drive = {};
      paused = true;
      ++pause_count;
      notice.clear();
    } else if (event.action == Action::toggle_gpu) {
      lock.emplace();
      if (!lock->held()) {
        outcome = {5, lock->busy() ? "GPU_BUSY" : "LOCK_ERROR", "Could not resume", {}, {}};
        feedback(outcome);
        ++busy_resumes;
        lock.reset();
      } else {
        editor->resume();
        const auto old = metrics;
        require(renderer.start(*lock, config.gpu, metrics, &editor->target()));
        accumulate(metrics, old);
        reloads.restore(renderer);
        paused = false;
        if (reach) {
          prime = true;
        }
        ++resume_count;
        frozen = {};
        visible.reset();
        feedback({});
      }
    } else if (event.action != Action::none) {
      notice.clear();
      outcome = input(event);
      prime |= event.action == Action::toggle_foam || event.action == Action::toggle_falls;
      feedback(outcome);
    }
    if (!quit) {
      poll_channel(script);
    }
    const auto snapshot = world->snapshot();
    const bool starting = prime && reach && config.terrain.water && !paused;
    if (starting) {
      // Advance the actual solver before showing the plunge pool. A new
      // solver starts at zero and cannot seek across missing submissions.
      prime_river(renderer, config.tick.value_or(80));
    }
    prime = false;
    const auto now = Clock::now();
    if (starting || snapshot != before || was_paused != paused || (reach && !submitted)) {
      fraction = 0;
    } else if (!paused && !config.tick && !config.freeze &&
               (snapshot->playing || reach || (config.preset != Scene::custom && preview.grass))) {
      const double step = config.preset == Scene::custom ? 2.0 : 1.0;
      fraction += script && !script->live()
                      ? step
                      : std::chrono::duration<double>(now - previous).count() * 60.0;
      // The SPH solver submits at most one fixed step with each draw.
      if (reach) {
        fraction = std::min(fraction, 1.99);
      }
      const auto elapsed = static_cast<std::uint32_t>(fraction);
      if (elapsed) {
        if (!snapshot->playing) {
          if (preview.grass) {
            for (std::uint32_t i = 0; i < elapsed; ++i) {
              if (auto status = preview.grass->step({}); !status) {
                throw Failure{{3, "MEADOW_FAILURE", std::string(status.message), {}, {}}};
              }
            }
            if (auto status = preview.grass->pack(); !status) {
              throw Failure{{3, "MEADOW_FAILURE", std::string(status.message), {}, {}}};
            }
          }
        } else {
          const auto start_position = preview.pose.body.position;
          if (preview.robot()) {
            drive_character();
          }
          require(preview.advance(elapsed));
          if (preview.robot()) {
            follow(start_position);
          }
        }
        motion_tick += elapsed;
        fraction -= elapsed;
      }
    }
    // Exposure follows the camera even in an unplayed draft. A fixed script
    // runs at 60 Hz in the gallery and at the original 30 Hz for scene files.
    const float exposure_dt_s =
        frame == 1 || config.tick || config.freeze || was_paused ? 0.F
        : script && !script->live()
            ? 1.F / (config.preset == Scene::custom ? 30.F : 60.F)
            : std::clamp(std::chrono::duration<float>(now - previous).count(), 0.F, .1F);
    previous = now;
    sync_ui();
    const bool last = quit || frame == config.frames || (script && script->done());
    const bool planes = script && script->needs_planes();
    if (paused) {
      require(editor->paused_frame(frozen.image.rgba));
      if (last && !script && !config.output.empty()) {
        if (visible != snapshot) {
          throw Failure{{3, "STALE_VIEW", "Resume before capturing a changed draft", {}, {}}};
        }
        shots.push_back(std::exchange(frozen, {}));
      }
    } else {
      const bool save_scene = last && !script && !config.output.empty();
      const auto draws = metrics.submitted_frames;
      capture(renderer, selected,
              planes       ? Capture::editor_planes
              : save_scene ? Capture::scene
                           : Capture::display,
              exposure_dt_s);
      submitted = metrics.submitted_frames != draws;
      if (prior_count != reload_count && prior_count < reload_usage.size()) {
        reload_usage[prior_count] = metrics.vram_used_bytes;
      }
    }
    // The separately linked editor probe draws the normal ImGui overlay
    // without layout tracing. Exclude setup, plane exports and JSON logging.
    if (counter && frame > 60 && !planes && !paused && event.action == Action::none) {
      ++steady_frames;
      steady_calls += counter() - initial_calls;
    }
    if (script) {
      const auto* scene = !planes ? nullptr : paused ? &frozen.image : &shots.back().image;
      const auto displayed = paused ? visible : brush ? brush : visible_scene();
      script->observe(event, outcome, editor->layout());
      script->record(*this, *displayed, scene, last);
      if (planes && !paused) {
        shots.pop_back();
      }
    }
    if (last || (script && !script->status())) {
      return;
    }
    if ((paused && !script) || (script && script->live())) {
      std::this_thread::sleep_until(now + std::chrono::milliseconds(paused ? 25 : 8));
    }
  }
}
} // namespace wind::capture
