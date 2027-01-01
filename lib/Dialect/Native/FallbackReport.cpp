//===- FallbackReport.cpp - Structured tier-1 fallback records ------------===//

#include "talos/Dialect/Native/FallbackReport.h"
#include "FallbackExplainStore.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/JSON.h"
#include <mutex>

using namespace mlir;

namespace talos::native {
std::string formatFileLocation(Location location) {
  std::string result;
  location->walk([&](Location nested) {
    if (auto file = dyn_cast<FileLineColLoc>(nested)) {
      result = (file.getFilename().getValue() + ":" + Twine(file.getLine()) +
                ":" + Twine(file.getColumn()))
                   .str();
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  return result;
}

namespace {
/// Never destroyed: the driver detaches its report file from a static
/// destructor, and destruction order across translation units is unspecified
/// (on macOS, locking a destroyed mutex throws).
std::mutex &getReportMutex() {
  static std::mutex *mutex = new std::mutex;
  return *mutex;
}
llvm::raw_ostream *reportStream = nullptr;
llvm::StringSet<> &getReportLines() {
  static auto *lines = new llvm::StringSet<>;
  return *lines;
}

/// Whether a record concerns the scheduling of the whole design rather than
/// one executor or cohort.
bool isDesignWide(const FallbackRecord &record) {
  return llvm::StringSwitch<bool>(record.kind)
      .Cases({"eval-disabled", "aot-disabled", "fanout-disabled",
              "clock-loop-disabled", "clock-loop-unshared", "runtime-body",
              "state-image-separate"},
             true)
      .Default(false);
}

} // namespace

llvm::StringRef describeFallbackReason(llvm::StringRef reason) {
  return llvm::StringSwitch<llvm::StringRef>(reason)
      .Case("conditional-wait",
            "waits for a condition, an event with iff or an "
            "event list containing a named event")
      .Case("dynamic-wait",
            "waits for a signal that is only known during the simulation")
      .Case("runtime-process-wait",
            "is started during the simulation and waits for a signal")
      .Case("unsupported-wait", "waits in a way that has no generated code")
      .Case("covergroup-clock",
            "samples a covergroup at an event that is only known during the "
            "simulation")
      .Cases({"fanout-owner-without-direct-body", "bytecode-fanout-owner",
              "runtime-owned-process"},
             "waits for signals but has no generated code for the clock loop")
      .Case("active-handoff-part",
            "continues after #0 or an event in code that is not generated")
      .Case("transition-observers",
            "toggle coverage or an activity file records every change")
      .Case("no-clock-process", "no process of the design is a clock with "
                                "delays that are known when it is compiled")
      .Case("path-delay-publication",
            "a specify path delays a variable that a process assigns")
      .Case("startup-process-handle",
            "initialization can obtain its handle with process::self(), so "
            "the runtime owns it and the processes it launches")
      .Case("mostly-runtime-design",
            "less than half of the design has generated code")
      .Case("eval-closure-rejected",
            "the generated body calls a service that needs the runtime")
      .Cases({"no-generated-executor", "no-executors"},
             "no process of the design has code that the clock loop can run")
      .Case("zero-or-computed-delay",
            "waits for #0 or for a delay that is computed")
      .Case("runtime-operation", "this operation has no generated code")
      .Case("runtime-variable",
            "generated code cannot access this variable or net here")
      .Case("process-end-observed",
            "another process can wait for the end of this one")
      .Case("wait-on-an-expression", "a process waits for this expression")
      .Case("exported-dpi-subroutine",
            "C code can call an exported subroutine at any time")
      .Case("coverage", "the design collects coverage")
      .Case("unshared-active-handoff",
            "stops in the middle for another process, for which the clock loop "
            "would have to share its time steps with other processes")
      .Case("unshared-clocking-event",
            "<= writes the clock of a clocking block, for which the clock loop "
            "would have to share its time steps with other processes")
      .Case("assertion-input-writer",
            "a disable iff reads a signal that may be written here, not "
            "provably by an assignment of combinational logic that takes "
            "effect at once")
      .Case("assertion-input-unproven",
            "a disable iff reads a signal whose writes are not all known to be "
            "assignments of combinational logic that take effect at once")
      .Case("event snapshots require runtime publication boundaries",
            "samples an event expression at every change of its operands")
      .Case("dynamic override ownership requires generic ordering",
            "uses force or a procedural continuous assignment on a signal "
            "that is only known during the simulation")
      .Case("unguarded-runtime-leaf",
            "a generated body contains a runtime call without a specialization "
            "guard")
      .Case("tier2-scc-without-direct-owner",
            "a combinational cycle has no generated body to run it")
      .Case("runtime-ordered-nba-owner",
            "a process requires runtime-ordered nonblocking assignments")
      .Case("exact-owner-miss",
            "a waiting process has no generated body to resume it")
      .Case("generic-scheduler-retry",
            "retrying compilation with the generic scheduler after eval "
            "lowering failed")
      .Default({});
}

namespace {
/// The remark --explain-scheduler prints for a design-wide record.
void explain(llvm::raw_ostream &os, const FallbackRecord &record) {
  if (record.location)
    if (std::string location = formatFileLocation(*record.location);
        !location.empty())
      os << location << ": ";
  os << "remark: "
     << llvm::StringSwitch<llvm::StringRef>(record.kind)
            .Case("clock-loop-disabled", "no fast clock loop: ")
            .Case("clock-loop-unshared",
                  "the fast clock loop stops while other processes wait: ")
            .Case("runtime-body",
                  "the fast clock loop leaves this block to the runtime: ")
            .Case("state-image-separate",
                  "the runtime keeps a second copy of the design state, which "
                  "costs time in every time step: ")
            .Default("no fast clock loop for the whole design: ");
  if (!record.process.empty())
    os << record.process << ": ";
  if (llvm::StringRef words = describeFallbackReason(record.reason);
      !words.empty()) {
    os << words;
    if (record.blocker)
      if (std::string place = formatFileLocation(*record.blocker);
          !place.empty())
        os << " (prevented at " << place << ')';
    os << '\n';
    return;
  }
  std::string reason = record.reason.str();
  llvm::replace(reason, '-', ' ');
  os << reason;
  if (!record.detail.empty())
    os << " (" << record.detail << ')';
  os << '\n';
}

/// Whether a record only repeats, without a process or a cause of its own,
/// that an earlier one turned the schedule off.
bool isConsequence(const FallbackRecord &record) {
  return record.kind == "aot-disabled" &&
         (record.reason == "partial-auto-fallback" ||
          record.reason == "partial-eval-disabled");
}
} // namespace

bool isFallbackReportEnabled(ModuleOp module) {
  return module &&
         (has<FallbackReport>(module) || has<ExplainScheduler>(module));
}

void reportFallback(ModuleOp module, const FallbackRecord &record) {
  if (!isFallbackReportEnabled(module))
    return;
  if (has<ExplainScheduler>(module) && isDesignWide(record)) {
    std::string remark;
    llvm::raw_string_ostream os(remark);
    explain(os, record);
    auto *dialect = module.getContext()->getLoadedDialect<NativeDialect>();
    auto *store =
        dialect
            ? dialect->getRegisteredInterface<detail::FallbackExplainStore>()
            : nullptr;
    bool shouldPrint = true;
    if (store) {
      std::lock_guard<std::mutex> lock(store->mutex);
      // Two analyses can come to the same finding within one context.
      bool repeats = isConsequence(record) && store->explained;
      store->explained |= record.kind != "clock-loop-disabled" &&
                          record.kind != "clock-loop-unshared" &&
                          record.kind != "runtime-body" &&
                          record.kind != "state-image-separate";
      shouldPrint = !repeats && store->printed.insert(remark).second;
    }
    if (shouldPrint) {
      std::lock_guard<std::mutex> lock(getReportMutex());
      llvm::errs() << remark;
      llvm::errs().flush();
    }
  }
  if (!has<FallbackReport>(module))
    return;
  llvm::json::Object object{{"kind", record.kind},
                            {"reason", record.reason}};
  if (!record.owner.empty())
    object["owner"] = record.owner;
  if (record.location)
    if (std::string location = formatFileLocation(*record.location);
        !location.empty())
      object["loc"] = std::move(location);
  if (record.blocker)
    if (std::string blocker = formatFileLocation(*record.blocker);
        !blocker.empty())
      object["blocker"] = std::move(blocker);
  if (!record.detail.empty())
    object["detail"] = record.detail;
  std::string line;
  llvm::raw_string_ostream os(line);
  os << llvm::json::Value(std::move(object)) << '\n';
  std::lock_guard<std::mutex> lock(getReportMutex());
  // A report file holds plain JSON lines; stderr tags each line so it reads
  // among other diagnostics.
  if (reportStream) {
    // A new plan can encounter the same cause at the same site. Keep
    // each distinct record across attempts, including the rejection
    // that caused the driver to replan.
    if (!getReportLines().insert(line).second)
      return;
    *reportStream << line;
    reportStream->flush();
    return;
  }
  llvm::errs() << "talos fallback: " << line;
  llvm::errs().flush();
}

void setFallbackReportStream(llvm::raw_ostream *stream) {
  std::lock_guard<std::mutex> lock(getReportMutex());
  reportStream = stream;
  getReportLines().clear();
}

} // namespace talos::native
