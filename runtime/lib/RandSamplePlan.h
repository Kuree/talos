//===- RandSamplePlan.h - Specialize and sample a compiled relation
//--------===//

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

struct talos_rt_random_state_v1;

namespace talos::random {
struct SamplerPlanView;
}

struct talos_rt_context;

namespace talos::runtime {
/// Exhausted: an exact sample needs more work than the runtime's budget.
enum class SamplerResult {
  Unavailable,
  Satisfiable,
  Unsatisfiable,
  OrderCycle,
  Invalid,
  Exhausted
};

/// Tentative history for one cyclic stage. The caller owns persistence and
/// publishes the next history only after every randomization stage succeeds.
/// `key` and `position` index the current domain's permutation; the opaque
/// `domain` bytes record that domain and the iteration's earlier values.
struct CyclicSampleRequest {
  uint32_t offset, width;
  uint64_t key, position;
  const uint8_t *previousDomain;
  size_t previousDomainSize;
  std::vector<uint8_t> domain;
};

/// Yield after the first function-priority stage. The caller evaluates the
/// newly ready pure functions against the tentative assignment, updates their
/// state captures, and resumes with this remaining mutable mask. Publication
/// of fields remains the caller's responsibility until every stage succeeds;
/// RNG draws consumed by earlier stages are committed on completion or on a
/// later stage failure so consecutive calls remain independent (18.5.11, 18.14).
/// An unsuccessful request leaves this result and the current stage's RNG
/// unchanged.
struct FunctionStageSampleRequest {
  std::vector<uint64_t> remainingMask;
  // A zero remaining mask can still precede a final function-result check.
  bool complete = false;
};

/// Sample the compiler-generated plan after binding state and frozen inputs.
/// Exact arbitrary-precision counts support uniform and weighted projections.
/// Failure commits no assignments; function-priority failure retains RNG draws
/// already consumed by completed earlier stages (18.5.11, 18.14).
/// A caller that validated this same bundle and capture-width inventory may
/// pass its borrowed view; it remains valid only for this call.
SamplerResult sampleRandomPlan(
    const uint8_t *program, size_t programSize, const uint64_t *start,
    const uint64_t *mutableMask, size_t assignmentWords,
    uint64_t constraintMask, const uint64_t *captures,
    const uint32_t *captureWidths, size_t captureCount, uint64_t *assignment,
    talos_rt_random_state_v1 *randomState = nullptr,
    const uint64_t *orderedMasks = nullptr, size_t orderedLayerCount = 0,
    CyclicSampleRequest *cyclic = nullptr,
    const random::SamplerPlanView *validatedPlan = nullptr,
    FunctionStageSampleRequest *functionStage = nullptr,
    talos_rt_context *context = nullptr);
} // namespace talos::runtime
