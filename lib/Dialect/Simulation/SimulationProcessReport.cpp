//===- SimulationProcessReport.cpp - Processes in the user's words --------===//

#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"

using namespace mlir;

namespace talos::sim {

static StringRef describeKind(EntryKind kind) {
  switch (kind) {
  case EntryKind::Initial:
    return "initial process";
  case EntryKind::Final:
    return "final procedure";
  case EntryKind::Always:
    return "always process";
  case EntryKind::AlwaysComb:
    return "always_comb process";
  case EntryKind::AlwaysFF:
    return "always_ff process";
  case EntryKind::AlwaysLatch:
    return "always_latch process";
  case EntryKind::Continuous:
    return "continuous assignment";
  case EntryKind::PortInput:
  case EntryKind::PortOutput:
  case EntryKind::PortInitialize:
    return "port connection";
  case EntryKind::Function:
    return "function";
  case EntryKind::Task:
    return "task";
  case EntryKind::Fork:
    return "fork branch";
  case EntryKind::Observer:
    return "expression";
  case EntryKind::RootInitializer:
    return "initialization";
  }
  return "process";
}

std::string describeProcess(SimFuncOp process) {
  std::string text = describeKind(process.getEntryKind()).str();
  auto design = process->getParentOfType<SimDesignOp>();
  std::optional<uint64_t> unit = process.getCodeUnitId();
  if (!design || !unit)
    return text;
  std::optional<uint64_t> scope;
  for (auto declaration : design.getOps<SimCodeUnitDeclOp>())
    if (declaration.getId() == *unit)
      scope = declaration.getScopeId();
  if (!scope)
    return text;
  for (auto declaration : design.getOps<SimScopeDeclOp>())
    if (declaration.getId() == *scope)
      if (std::optional<StringRef> name = declaration.getHierarchicalName())
        text += " in " + name->str();
  return text;
}

void reportProcessFallback(ModuleOp module, StringRef kind, StringRef reason,
                           SimFuncOp process, std::optional<Location> location,
                           std::string detail) {
  if (!native::isFallbackReportEnabled(module))
    return;
  native::reportFallback(
      module, {kind, reason, process ? process.getSymName() : StringRef{},
               location, std::nullopt, std::move(detail),
               process ? describeProcess(process) : std::string{}});
}

} // namespace talos::sim
