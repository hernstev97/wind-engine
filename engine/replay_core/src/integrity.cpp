#include "integrity.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace wind::replay::detail {
namespace {

using Word = std::uint32_t;
using State = std::array<Word, 8>;

void append_hex(std::string& out, std::uint64_t value, unsigned digits) {
  while (digits > 0) {
    --digits;
    out.push_back("0123456789abcdef"[(value >> (digits * 4U)) & 15U]);
  }
}

// SHA-256 compression, FIPS 180-4 sections 4.2.2 and 6.2.2. Keep the CPU
// build independent of the asset importer and optional CPU instruction sets.
void compress(State& state, std::span<const unsigned char, 64> block) {
  static constexpr std::array<Word, 64> constants{
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
      0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
      0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
      0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
      0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
      0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
      0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
      0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
      0xc67178f2};
  std::array<Word, 64> words{};
  for (std::size_t i = 0; i < block.size(); ++i) {
    words[i / 4] = (words[i / 4] << 8U) | block[i];
  }
  for (std::size_t i = 16; i < words.size(); ++i) {
    const auto x = words[i - 15];
    const auto y = words[i - 2];
    words[i] = words[i - 16] + (std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3U)) + words[i - 7] +
               (std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10U));
  }
  auto [a, b, c, d, e, f, g, h] = state;
  for (std::size_t i = 0; i < words.size(); ++i) {
    const auto t1 = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) +
                    ((e & f) ^ (~e & g)) + constants[i] + words[i];
    const auto t2 =
        (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  const State increment{a, b, c, d, e, f, g, h};
  for (std::size_t i = 0; i < state.size(); ++i) {
    state[i] += increment[i];
  }
}

} // namespace

std::string fnv1a64(std::string_view bytes) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const char byte : bytes) {
    hash ^= static_cast<unsigned char>(byte);
    hash *= 1099511628211ULL;
  }
  std::string result;
  append_hex(result, hash, 16);
  return result;
}

std::string sha256(std::string_view bytes) {
  State state{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
              0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  const std::uint64_t bits = bytes.size() * 8ULL;
  std::array<unsigned char, 64> block{};
  while (bytes.size() >= block.size()) {
    std::memcpy(block.data(), bytes.data(), block.size());
    compress(state, block);
    bytes.remove_prefix(block.size());
  }
  block.fill(0);
  std::ranges::copy(bytes, block.begin());
  block[bytes.size()] = 0x80;
  if (bytes.size() >= 56) {
    compress(state, block);
    block.fill(0);
  }
  for (unsigned i = 0; i < 8; ++i) {
    block[63U - i] = static_cast<unsigned char>(bits >> (8U * i));
  }
  compress(state, block);
  std::string result;
  result.reserve(64);
  for (auto word : state) {
    append_hex(result, word, 8);
  }
  return result;
}

} // namespace wind::replay::detail
