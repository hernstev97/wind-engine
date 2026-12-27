#pragma once

#include <string>
#include <string_view>

namespace wind::replay::detail {

std::string fnv1a64(std::string_view bytes);
std::string sha256(std::string_view bytes);

} // namespace wind::replay::detail
