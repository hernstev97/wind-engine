#pragma once

#include "scan.hpp"

#include <cstddef>
#include <vector>

namespace wind::importer {
using Mesh = std::vector<assets::Corner>;
[[nodiscard]] Mesh simplify(const Mesh& mesh, std::size_t target_faces);
} // namespace wind::importer
