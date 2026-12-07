//===- LocalUnknownAnalysis.h - X/Z inside one gated activation -*- C++ -*-
//===//
//
// Classifies accesses for guarded activation copies. `schedule.known.roots`
// checks that each root's unknown plane matches `simulation.steady_unknown`.
// Outside the pattern, gated reads load only values and known stores leave the
// zero unknown bits unchanged. Pattern reads retain their constant unknown
// masks and original value bits, preserving X versus Z; a possible intervening
// write prevents that substitution.
//
// Packed net reads additionally use sparse backward demand (LRM 7.2.1, 7.4.1,
// 11.5.1). Their per-entry guards test only demanded bits not overwritten on
// every path. Unknown bits outside that projection may be dropped only because
// every observable/unsupported user demands its full input. Dense write facts
// still account for X/Z written before each read (4.6-4.7). Only isolated,
// strong, exclusive, undelayed contributions transfer their payload masks to
// net state (6.3.2, 6.6.1); all other resolved writes revoke the assumptions.
// A known publication may omit an unknown-plane store only when its old
// destination bits are also proved known, using the same dense write facts.
// Raw driver planes are still stored exactly; their entry state may differ.
// Untouched Z holes and explicit X publications retain their exact values.
//
// Dense CFG facts track bits that preceding writes may make unknown. Sparse
// value facts track which computed bits may hold X/Z; both reach a joint fixed
// point. Callee summaries bound writes through formals. Unknown callee effects
// invalidate storage and net facts. Private allocations remain local under the
// simulation call ABI.
//
// Each segment has one entry check after earlier segments' writes. The check
// covers required roots, live-in values known only in the copy, and private
// slots whose contents can predate the segment. Bits defined on every path
// before a read need no entry test.
//
// Reads outside the entry proof can be checked where they load. On X/Z the
// copy resumes the original body after that read, carrying live values so no
// effect runs twice. Unresolved roots, potentially invalid selectors, and reads
// reachable from an X/Z write retain both planes. See ReadKind and Segment for
// the resulting access classifications and checks.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_ANALYSIS_LOCALUNKNOWNANALYSIS_H
#define TALOS_ANALYSIS_LOCALUNKNOWNANALYSIS_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/Operation.h"
#include "mlir/Support/LLVM.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <utility>

namespace mlir {
class SymbolTableCollection;
}

namespace talos::sim {
class SimFuncOp;
}

namespace talos::analysis {

class LocalUnknownAnalysis {
public:
  enum class ReadKind : uint8_t {
    /// Loads only its value plane in the gated copy. For a projected packed
    /// net snapshot, only demanded bits are certified; no other consumer can
    /// observe the omitted bits of its unknown plane.
    Gated,
    /// Carries no unknown plane.
    TwoState,
    /// Never executes.
    Dead,
    /// Function-private storage.
    Local,
    /// No admitted entry proof, either unresolved provenance or policy.
    Unresolved,
    /// A dynamic selection that may be invalid in the copy (7.4.5, 11.5.1).
    Dynamic,
    /// An X/Z write of the activation may reach it.
    Written,
    /// Tested where it loads; the copy continues in the original body at
    /// this read when it holds X/Z, and treats it as known after.
    Checked,
  };

  /// Segments of a body: `segments` maps every operation, nested ones
  /// included, to its segment, and `begins` holds the first operation of
  /// every segment after the first. Without one the body is one segment.
  struct Segmentation {
    llvm::DenseMap<mlir::Operation *, unsigned> segments;
    llvm::DenseSet<mlir::Operation *> begins;
    unsigned count = 1;
  };
  /// What the entry check of one segment tests, and what the copy saves.
  struct Segment {
    /// The storage roots the check tests, by descriptor, sorted: those of
    /// the segment's gated reads and known stores.
    llvm::SmallVector<uint64_t, 0> gate;
    struct BitRange {
      uint64_t descriptor, low, width;
    };
    /// Demanded net bits whose contents may precede the segment. These are
    /// checked directly at each entry; no whole-root knownness is inferred.
    llvm::SmallVector<BitRange, 0> netGate;
    /// Estimated unknown-plane instructions removed beyond facts the
    /// original body already proves. Accesses use their transferred value
    /// width, not the possible-address hull used to check soundness.
    uint64_t benefit = 0;
    /// Static duplication penalty: estimated executable work of copied
    /// operations that earn no residual benefit. Their remaining unknown
    /// planes count; constants, static reference views and representation-only
    /// casts emit no work. Uses the same scalar-instruction units as `benefit`.
    uint64_t unchangedWork = 0;
    /// Reads the copy tests where they load.
    unsigned checks = 0;
    /// Private allocations whose contents the entry check tests: known reads
    /// of the copy find them as the previous segment left them.
    llvm::SetVector<sim::SimRefAllocOp> slotChecks;
    /// Four-state values from other segments that only the copy proves
    /// known: the entry check tests them.
    llvm::SetVector<mlir::Value> liveIns;
    /// Some value from another segment that only the copy proves known has
    /// no fixed bit image to test, so the segment cannot be versioned.
    bool untestable = false;
  };

  /// What a caller may assume about one callee.
  struct CalleeSummary {
    /// The callee may write design storage or a net other than through the
    /// references in `storedFormals`, or has effects the analysis does not
    /// model.
    bool writes = true;
    /// Its results are known whenever every four-state argument is.
    bool knownResults = false;
    /// The formals whose referenced storage the callee may store to, sorted.
    llvm::SmallVector<unsigned, 2> storedFormals;
    /// Every such store writes a value known whenever every four-state
    /// argument is.
    bool knownFormalStores = false;
  };
  /// Summaries by function name.
  using CalleeSummaries = llvm::StringMap<CalleeSummary>;
  /// Summarize every called function of `design`, callees before callers.
  /// The functions of a recursive cycle keep the conservative default.
  static CalleeSummaries summarize(sim::SimDesignOp design,
                                   const HandleDataflowAnalysis &handles);

  struct Options {
    const Segmentation *segmentation = nullptr;
    /// Calls to other functions use these summaries; without one a call may
    /// write anything and returns four-state results.
    const CalleeSummaries *callees = nullptr;
    /// Summarize a callee: its four-state arguments are known and no read is
    /// gated.
    bool summary = false;
    /// Reads the function already proves known, such as the inductively
    /// two-state reads of a guarded two-state variant: known in both copies
    /// and never gated.
    llvm::function_ref<bool(mlir::Operation *)> provenKnownRead = nullptr;
    /// Whether reads may be tested where they load.
    bool checks = false;
    /// Whether bits [low, high) of root `descriptor` include bits of its
    /// steady pattern (`simulation.steady_unknown`). A gated read of such
    /// bits loads them as a constant X, so its value stays four-state; a
    /// dynamic selection over them is not gated.
    llvm::function_ref<bool(uint64_t, uint64_t, uint64_t)> staysUnknown =
        nullptr;
    /// Stores the original body already lowers value-only, such as a valid
    /// write to an inductively two-state root in a guarded variant. Their
    /// known-store proof needs no extra gate and earns no new savings.
    llvm::function_ref<bool(mlir::Operation *)> provenKnownStore = nullptr;
    /// Ignore entry-read candidates whose downstream unknown-plane work is
    /// smaller than this cost. They retain exact four-state semantics rather
    /// than adding a premise that may block unrelated work in a fused body.
    unsigned minimumReadWork = 0;
    /// A declaration snapshot shared by function workers of one pass. Its
    /// declarations must stay unchanged for the analysis lifetime. Without
    /// one the analysis obtains its own content-validated snapshot.
    const IsolatedWireDriverTopology *topology = nullptr;
    /// Callee resolution shared by every analysis of one design. The design's
    /// symbols must stay unchanged for the analysis lifetime; concurrent
    /// workers must share a locked collection. Without one, the analysis
    /// builds the design's whole symbol table for itself.
    mlir::SymbolTableCollection *symbols = nullptr;
  };

  /// `handles` must describe the references of `function`.
  LocalUnknownAnalysis(sim::SimFuncOp function,
                       const HandleDataflowResult &handles,
                       const Options &options);
  LocalUnknownAnalysis(sim::SimFuncOp function,
                       const HandleDataflowResult &handles)
      : LocalUnknownAnalysis(function, handles, Options()) {}

  ReadKind getKind(mlir::Operation *read) const;
  bool isGated(mlir::Operation *read) const {
    return getKind(read) == ReadKind::Gated;
  }
  /// Whether `store` may omit its destination unknown-plane write in the
  /// gated copy. A driver publication still stores both raw planes.
  bool isKnownStore(mlir::Operation *store) const {
    return knownStores.contains(store);
  }
  /// Canonical reads in walk order.
  llvm::ArrayRef<mlir::Operation *> getReads() const { return reads; }
  llvm::ArrayRef<Segment> getSegments() const { return segments; }
  /// The first segment's check and savings: the whole body's without a
  /// segmentation.
  llvm::ArrayRef<uint64_t> getGate() const {
    return segments.empty() ? llvm::ArrayRef<uint64_t>() : segments[0].gate;
  }
  /// Estimated unknown-plane instructions the gated copy removes, counted
  /// once per operation.
  uint64_t getBenefit() const {
    return segments.empty() ? 0 : segments[0].benefit;
  }
  /// Whether `value` is known whenever the gated copy computes it.
  bool isKnownInCopy(mlir::Value value) const {
    return knownInCopy.contains(value);
  }
  /// Whether `value` is known in the original body as well.
  bool isKnownInOriginal(mlir::Value value) const {
    return knownInOriginal.contains(value);
  }
  /// Whether `block` never executes in the gated copy.
  bool isDeadBlock(mlir::Block *block) const {
    return deadBlocks.contains(block);
  }
  /// Why no read can be gated, or empty.
  llvm::StringRef getFailure() const { return failure; }

  static llvm::StringRef stringify(ReadKind kind);

private:
  llvm::SmallVector<mlir::Operation *, 0> reads;
  llvm::DenseMap<mlir::Operation *, ReadKind> kinds;
  llvm::DenseSet<mlir::Operation *> knownStores;
  llvm::SmallVector<Segment, 0> segments;
  llvm::DenseSet<mlir::Value> knownInCopy, knownInOriginal;
  llvm::DenseSet<mlir::Block *> deadBlocks;
  llvm::StringRef failure;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_LOCALUNKNOWNANALYSIS_H
