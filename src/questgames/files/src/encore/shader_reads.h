// What a shader reads of its descriptor sets, out of its SPIR-V: which bindings, and what kind of image or buffer it takes each for.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hle/vulkan/bound_sets.cpp (#294). A set layout says "a sampled image" and nothing more; whether that is a flat picture, one of two
// layers for the two eyes, a cube, of floats or of integers is in the shader alone. And a pipeline layout may have sets that no shader of
// the pipeline reads: Vulkan wants those bound no more than the driver does (those "statically used").
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace encore {
struct Read {
  enum class Dim : std::uint8_t { d1, d2, d3, cube, rect, buffer, subpass, none };  // SPIR-V's numbers; none: not an image
  enum class Number : std::uint8_t { real, sint, uint };
  std::uint32_t set = 0, binding = 0;
  Dim dim = Dim::none;
  Number number = Number::real;
  bool layered = false, multisampled = false, depth = false;
  std::uint8_t format = 0;  // of a storage image, SPIR-V's number; 0: not said
  friend bool operator==(const Read&, const Read&) = default;
};

inline bool before(const Read& a, const Read& b) { return a.set != b.set ? a.set < b.set : a.binding < b.binding; }

// In order of set and binding, each binding once. Nothing: this is no SPIR-V that we can read, and the shader may read anything.
// A variable counts as read when its number stands anywhere in a function's instructions. That can say too much (a constant of the
// same value), never too little.
inline std::optional<std::vector<Read>> shader_reads(std::span<const std::uint32_t> code) {
  if (code.size() < 5 || code[0] != 0x07230203) return std::nullopt;
  struct Type {
    std::uint32_t op = 0, inner = 0;
    Read read;
    bool sint = false;
  };
  struct Variable {
    std::uint32_t type = 0, set = 0, binding = 0;
    bool has_set = false, has_binding = false, is_variable = false, read = false;
  };
  std::unordered_map<std::uint32_t, Type> types;
  std::unordered_map<std::uint32_t, Variable> variables;  // whatever has a set or a binding
  bool function = false;
  for (std::size_t i = 5; i < code.size();) {
    const auto count = code[i] >> 16, op = code[i] & 0xffff;
    if (!count || count > code.size() - i) return std::nullopt;
    const auto w = code.subspan(i, count);
    i += count;
    if (op == 54) function = true;  // OpFunction: all types, decorations and variables came before
    if (function) {
      for (std::size_t k = 1; k < w.size(); ++k)
        if (const auto v = variables.find(w[k]); v != variables.end()) v->second.read = true;
      continue;
    }
    switch (op) {
      case 71:  // OpDecorate
        if (w.size() >= 4 && (w[2] == 33 || w[2] == 34)) {
          auto& v = variables[w[1]];
          if (w[2] == 33) v.binding = w[3], v.has_binding = true;
          else v.set = w[3], v.has_set = true;
        }
        break;
      case 74: case 75: return std::nullopt;  // decorations given to groups: no compiler of these games' time writes them
      case 21: if (w.size() >= 4) types[w[1]] = {op, 0, {}, w[3] != 0}; break;  // OpTypeInt
      case 25:  // OpTypeImage: number's type, dim, depth, arrayed, multisampled, sampled, format
        if (w.size() >= 9) {
          Type t{op, 0, {}};
          t.read.dim = w[3] <= 6 ? Read::Dim(w[3]) : Read::Dim::d2;
          if (const auto n = types.find(w[2]); n != types.end() && n->second.op == 21)
            t.read.number = n->second.sint ? Read::Number::sint : Read::Number::uint;
          t.read.depth = w[4] == 1;
          t.read.layered = w[5] != 0;
          t.read.multisampled = w[6] != 0;
          t.read.format = w[7] == 2 ? std::uint8_t(w[8]) : 0;
          types[w[1]] = t;
        }
        break;
      case 27: case 28: case 29:  // OpTypeSampledImage, OpTypeArray, OpTypeRuntimeArray
        if (w.size() >= 3) types[w[1]] = {op, w[2], {}};
        break;
      case 32: if (w.size() >= 4) types[w[1]] = {op, w[3], {}}; break;  // OpTypePointer
      case 59:  // OpVariable
        if (w.size() >= 4)
          if (const auto v = variables.find(w[2]); v != variables.end()) v->second.type = w[1], v->second.is_variable = true;
        break;
      default: break;
    }
  }
  std::vector<Read> reads;
  for (const auto& [id, v] : variables) {
    if (!v.is_variable || !v.read || !v.has_set || !v.has_binding) continue;
    Read r;
    auto t = types.find(v.type);
    for (int depth = 0; depth < 8 && t != types.end() && t->second.op != 25 && t->second.inner; ++depth) t = types.find(t->second.inner);
    if (t != types.end() && t->second.op == 25) r = t->second.read;
    r.set = v.set;
    r.binding = v.binding;
    reads.push_back(r);
  }
  // the image before the sampler that shares its number, or the order of the variables would decide
  std::sort(reads.begin(), reads.end(), [](const Read& a, const Read& b) { return before(a, b) || (!before(b, a) && a.dim < b.dim); });
  reads.erase(std::unique(reads.begin(), reads.end(), [](const Read& a, const Read& b) { return !before(a, b) && !before(b, a); }), reads.end());
  return reads;
}

// Of a pipeline's stages together
inline std::vector<Read> reads_of_both(const std::vector<Read>& a, const std::vector<Read>& b) {
  std::vector<Read> all = a;
  for (const auto& r : b) {
    const auto at = std::lower_bound(all.begin(), all.end(), r, before);
    if (at == all.end() || before(r, *at)) all.insert(at, r);
    else if (at->dim == Read::Dim::none) *at = r;
  }
  return all;
}
}  // namespace encore
