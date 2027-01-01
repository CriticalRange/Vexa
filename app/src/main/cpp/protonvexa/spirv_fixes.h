// VEXA_FIXES shared with the x86 runtime (FEX/ThunkLibs/libvulkan/vulkan_spirv_fixes.inc). Keep equal.
#pragma once
// VEXA_FIXES: fix invalid OpConstantComposite instructions whose constituents
// are specialization constants. Some shader generators emit those even though
// the SPIR-V spec forbids mixing; Mali then folds the spec constants to their
// defaults and renders black. Rewriting the opcode to OpSpecConstantComposite
// is word-count neutral and spec-correct for any result type, so we patch the
// instruction word in place. See SPIRV-Tools fix_mali_spec_constant_composite_pass.

#include <cstdint>
#include <cstddef>
#include <vector>

namespace {
constexpr uint32_t kVexaSpirvMagic = 0x07230203;
constexpr uint32_t kVexaOpConstantComposite = 44;
// OpSpecConstantTrue .. OpSpecConstantOp
constexpr uint32_t kVexaOpSpecConstantFirst = 48;
constexpr uint32_t kVexaOpSpecConstantComposite = 51;
constexpr uint32_t kVexaOpSpecConstantLast = 52;

// Validate before allocating, and keep only candidate instruction offsets. The
// common module without specialization constants or composites needs no scratch
// allocation; fixpoint passes never walk unrelated instructions.
static std::vector<size_t> VexaFindSpecCompositeFixes(const uint32_t* words, size_t count) {
  if (!words || count < 5 || words[0] != kVexaSpirvMagic) return {};
  const uint32_t bound = words[3];
  if (bound == 0 || bound > (1u << 22)) return {};
  size_t composites = 0;
  bool hasSpec = false;
  for (size_t i = 5; i < count;) {
    const uint32_t wc = words[i] >> 16, op = words[i] & 0xffff;
    if (wc == 0 || wc > count - i) return {};
    if (op == kVexaOpConstantComposite && wc >= 3) ++composites;
    if (op >= kVexaOpSpecConstantFirst && op <= kVexaOpSpecConstantLast && wc >= 3 && words[i + 2] < bound) hasSpec = true;
    i += wc;
  }
  if (!hasSpec || !composites) return {};
  std::vector<bool> spec(bound, false);
  std::vector<size_t> candidates;
  candidates.reserve(composites);
  for (size_t i = 5; i < count;) {
    const uint32_t wc = words[i] >> 16, op = words[i] & 0xffff;
    if (op >= kVexaOpSpecConstantFirst && op <= kVexaOpSpecConstantLast && wc >= 3 && words[i + 2] < bound) spec[words[i + 2]] = true;
    if (op == kVexaOpConstantComposite && wc >= 3) candidates.push_back(i);
    i += wc;
  }
  std::vector<size_t> fixes;
  bool progress;
  do {
    progress = false;
    for (auto& candidate : candidates) {
      if (!candidate) continue;
      const size_t i = candidate;
      const uint32_t wc = words[i] >> 16;
      for (uint32_t k = 3; k < wc; ++k) {
        const uint32_t id = words[i + k];
        if (id < bound && spec[id]) {
          fixes.push_back(i);
          const uint32_t result = words[i + 2];
          if (result < bound) spec[result] = true;
          candidate = 0;
          progress = true;
          break;
        }
      }
    }
  } while (progress);
  return fixes;
}
} // namespace

// Analyze once, then copy only modules which actually require rewriting. Caller
// storage and malformed modules remain untouched, including on a late bad word.
[[maybe_unused]] static uint32_t VexaFixSpecConstantComposites(const uint32_t* words, size_t count, std::vector<uint32_t>& fixed) {
  const auto fixes = VexaFindSpecCompositeFixes(words, count);
  if (fixes.empty()) return 0;
  fixed.assign(words, words + count);
  for (const auto i : fixes) fixed[i] = (fixed[i] & 0xffff0000u) | kVexaOpSpecConstantComposite;
  return static_cast<uint32_t>(fixes.size());
}
