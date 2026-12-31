//===- WaitReadTable.h - Subscriptions for source reads --------*- C++ -*-===//
#ifndef TALOS_DIALECT_SIMULATION_WAITREADTABLE_H
#define TALOS_DIALECT_SIMULATION_WAITREADTABLE_H

#include "llvm/ADT/StringRef.h"
#include <cstdint>
#include <optional>

namespace talos::sim {

enum class WaitReadKind : uint8_t {
  Variable,
  Trigger,
  ClockingInput,
  Automatic
};
enum class WaitSampleContext : uint8_t {
  Live,
  Sampled,
  DynamicSampled,
  Past,
  ValueChange
};
enum class WaitUse : uint8_t { Value, Trigger, Sample, History };

struct WaitUseSpec {
  WaitUse use;
  llvm::StringLiteral attrName;
  bool usesSampledPass;
  bool requiresSite;
};

inline constexpr WaitUseSpec kWaitUseTable[] = {
    {WaitUse::Value, "value", false, false},
    {WaitUse::Trigger, "trigger", false, false},
    {WaitUse::Sample, "sample", true, false},
    {WaitUse::History, "history", true, true},
};

inline constexpr const WaitUseSpec &waitUseSpec(WaitUse use) {
  return kWaitUseTable[static_cast<unsigned>(use)];
}

inline std::optional<WaitUseSpec> lookupWaitUse(llvm::StringRef name) {
  for (const auto &spec : kWaitUseTable)
    if (spec.attrName == name)
      return spec;
  return std::nullopt;
}

// A change function compares the current sample with history. A trigger or
// clocking input already supplies the current sample. An automatic variable
// supplies its current value even under $past (15.5.3, 16.5.1, 16.9.3).
struct WaitSubscriptionPlan {
  WaitUse use;
  bool alsoHistory = false;
};

inline constexpr WaitSubscriptionPlan
waitSubscriptionFor(WaitReadKind kind, WaitSampleContext context) {
  constexpr WaitSubscriptionPlan value{WaitUse::Value},
      trigger{WaitUse::Trigger}, sample{WaitUse::Sample},
      history{WaitUse::History};
  constexpr WaitSubscriptionPlan table[][5] = {
      // Live, sampled, dynamic sampled, past, value change
      {value, sample, history, history, {WaitUse::Sample, true}},
      {trigger, trigger, trigger, history, {WaitUse::Trigger, true}},
      {value, value, value, history, {WaitUse::Value, true}},
      {value, value, value, value, value},
  };
  return table[static_cast<unsigned>(kind)][static_cast<unsigned>(context)];
}

} // namespace talos::sim
#endif
