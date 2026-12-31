//===- MonitorWatchAnalysis.cpp - Monitors without subscriptions ---------===//

#include "talos/Analysis/MonitorWatchAnalysis.h"

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/MonitorWatch.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace talos::analysis {
namespace {

/// The 64-bit words of the state that `binding` reads, at most, or nothing if
/// it reads anything but fixed ranges of static storage and nets.
std::optional<uint64_t> countStaticWords(sim::SimObserverBindOp binding,
                                         const HandleFacts &facts) {
  // The runtime follows such a capture to what it refers to.
  if (llvm::any_of(binding.getCaptures(), [](Value capture) {
        return isa<sim::ArgumentRefType>(capture.getType());
      }))
    return std::nullopt;
  uint64_t words = 0;
  for (Value dependency : binding.getDependencies()) {
    if (!isa<sim::RefType, sim::NetType>(dependency.getType()))
      return std::nullopt;
    auto found = facts.find(dependency);
    if (found == facts.end())
      return std::nullopt;
    const HandleFact &fact = found->second;
    const uint64_t width = fact.width ? fact.width : fact.rootWidth;
    if (!fact.descriptor || fact.dynamic || width == 0 ||
        (fact.resource != schedule::ComputeResourceKind::Storage &&
         fact.resource != schedule::ComputeResourceKind::Net) ||
        fact.low > fact.rootWidth || width > fact.rootWidth - fact.low)
      return std::nullopt;
    // The range may begin and end inside a word.
    words += width / 64 + 2;
  }
  return words;
}

bool subscribesToNothing(sim::SimFuncOp function, uint64_t &remaining) {
  if (!sim::has<sim::metadata::PersistentMonitor>(function))
    return false;
  const HandleFacts facts = deriveHandleFacts(function);
  uint64_t maximum = 0;
  for (Block &block : function.getBody()) {
    Operation *wait = block.getTerminator();
    if (!sim::isSuspensionOp(wait) || isa<sim::SimSuspendForeverOp>(wait))
      continue;
    auto observe = dyn_cast<sim::SimSuspendObserveOp>(wait);
    if (!observe || !observe.getConditions().empty())
      return false;
    uint64_t words = 0;
    for (Value primary : observe.getPrimaries()) {
      auto binding = primary.getDefiningOp<sim::SimObserverBindOp>();
      std::optional<uint64_t> count =
          binding ? countStaticWords(binding, facts) : std::nullopt;
      if (!count)
        return false;
      words += *count;
    }
    if (words > remaining)
      return false;
    maximum = std::max(maximum, words);
  }
  remaining -= maximum;
  return true;
}

} // namespace

MonitorWatchAnalysis::MonitorWatchAnalysis(ArrayRef<sim::SimFuncOp> functions) {
  uint64_t remaining = TALOS_RT_MAX_MONITOR_WATCH_WORDS;
  for (sim::SimFuncOp function : functions)
    if (subscribesToNothing(function, remaining))
      monitors.insert(function);
  if (monitors.empty())
    return;
  // An observer that anything else refers to is not theirs alone.
  llvm::StringMap<bool> onlyMonitors;
  for (sim::SimFuncOp function : functions) {
    const bool watched = isWatched(function);
    function.walk([&](Operation *operation) {
      for (NamedAttribute attribute : operation->getAttrs())
        if (auto symbol = dyn_cast<FlatSymbolRefAttr>(attribute.getValue()))
          onlyMonitors.try_emplace(symbol.getValue(), true).first->second &=
              watched;
    });
  }
  for (sim::SimFuncOp function : functions)
    if (function.getEntryKind() == sim::EntryKind::Observer &&
        onlyMonitors.lookup(function.getSymName()))
      arguments.insert(function);
}

MonitorWatchAnalysis MonitorWatchAnalysis::compute(sim::SimDesignOp design) {
  SmallVector<sim::SimFuncOp> functions;
  if (design)
    llvm::append_range(functions, design.getOps<sim::SimFuncOp>());
  return MonitorWatchAnalysis(functions);
}

} // namespace talos::analysis
