#pragma once

#include "session.hpp"
#include "staging.hpp"
#include "video.hpp"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace wind::capture {

struct Step {
  Json input;
  std::vector<Event> samples;
  std::vector<render::Camera> path;
  std::string widget, capture;
  std::uint32_t frames{}, changes{};
};

// A file uses a fixed 30 Hz clock. A live driver can stream the same events
// on stdin while worldctl, file reloads and Jolt keep running in real time.
class Script final {
public:
  explicit Script(const Arguments& config);
  void start();
  [[nodiscard]] const PanelSize& panel_size() const {
    return panel_size_;
  }
  [[nodiscard]] bool live() const {
    return live_;
  }
  [[nodiscard]] Input next(Session& session);
  [[nodiscard]] bool done() const;
  [[nodiscard]] bool needs_planes() const;
  void observe(const Input& event, const Status& result, const Layout& layout);
  void record(const Session& session, const world::Snapshot& visible, const render::Readback* scene,
              bool last);
  void ipc(const Json& response);
  void publish(Json& report);
  [[nodiscard]] const Status& status() const {
    return status_;
  }

private:
  [[nodiscard]] Step parse_step(const Json& input);
  [[nodiscard]] std::optional<Step> read_step();
  void target(Step& step, const Layout& layout);
  [[nodiscard]] Json receipt(const Step& step, const Session& session,
                             const world::Snapshot& visible, const render::Readback* scene);
  void fail(std::string code, std::string why);
  [[nodiscard]] bool end_step() const;

  const Arguments& config_;
  bool live_{}, planes_{}, eof_{};
  PanelSize panel_size_;
  std::vector<Step> steps_;
  std::optional<Step> active_;
  std::size_t next_{}, offset_{};
  std::uint64_t frame_{}, action_frame_{}, clipped_{};
  std::set<std::string> names_;
  std::string incoming_, widget_, action_, command_;
  std::uint32_t widget_id_{};
  Json ipc_events_ = Json::array();
  Status status_, outcome_;
  std::uint32_t visible_revision_{};
  std::string visible_hash_;
  std::optional<PendingDirectory> directory_, external_video_;
  fs::path folder_;
  std::ofstream layouts_, events_;
  Json hashes_;
  Video video_;
};
} // namespace wind::capture
