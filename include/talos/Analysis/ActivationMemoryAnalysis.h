//===- ActivationMemoryAnalysis.h - Activation memory facts ----*- C++ -*-===//
#ifndef TALOS_ANALYSIS_ACTIVATIONMEMORYANALYSIS_H
#define TALOS_ANALYSIS_ACTIVATIONMEMORYANALYSIS_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/DenseSet.h"
#include <optional>
#include <string>
#include <tuple>

namespace talos::analysis {

/// Dense, source-ordered must-definition analysis of one activation. Bounded
/// induction values partition the lattice; unknown input branches join by
/// intersection. Partitioning is analysis-only: loops are never replicated in
/// executable IR. Unknown loop-carried values join to conservative may facts;
/// exhaustion of the partition budget invalidates the result.
///
/// This proves memory coverage, not permission to coalesce publications or to
/// execute an inactive process. In particular, repeated writes require a
/// separate whole-program observation/activation proof.
class ActivationMemoryAnalysis {
public:
  /// OrderingAccesses describes incoming design storage and nets even when
  /// the activation also reports already captured values. Such a footprint
  /// can order an existing executor. It cannot certify fusion or repetition.
  enum class DependencyMode {
    Accesses,
    Inputs,
    ReachingValues,
    OrderingAccesses
  };
  /// Descriptor namespaces are disjoint in the activation graph. Bit 63 is
  /// reserved for private slots; bit 62 distinguishes nets from storage.
  static constexpr uint64_t netRootTag = uint64_t{1} << 62;
  static std::optional<uint64_t> getRoot(schedule::ComputeResourceKind resource,
                                         uint64_t descriptor) {
    if (descriptor >= netRootTag)
      return std::nullopt;
    if (resource == schedule::ComputeResourceKind::Storage)
      return descriptor;
    if (resource == schedule::ComputeResourceKind::Net)
      return descriptor | netRootTag;
    return std::nullopt;
  }
  using Range = analysis::Range;
  using Ranges = analysis::Ranges;
  /// Precise sub-location inside a container variable (queue, dynamic array,
  /// or associative array). `Whole` conservatively covers the entire container;
  /// `IntKey` / `StringKey` identify a constant index or key, and
  /// `[low, low + width)` narrows to a constant bit range or aggregate field
  /// when `wholeElement` is false.
  struct ElementKey {
    enum class Kind : uint8_t { Whole, IntKey, StringKey };
    Range container{};
    Kind kind = Kind::Whole;
    uint64_t intKey = 0;
    std::string stringKey;
    uint64_t low = 0;
    uint64_t width = 0;
    bool wholeElement = true;

    static ElementKey whole(Range container) {
      ElementKey key;
      key.container = container;
      key.kind = Kind::Whole;
      return key;
    }

    bool overlaps(const ElementKey &other) const {
      if (container.root != other.container.root ||
          !(container.low < other.container.low + other.container.width &&
            other.container.low < container.low + container.width))
        return false;
      if (kind == Kind::Whole || other.kind == Kind::Whole)
        return true;
      if (kind != other.kind)
        return false;
      if (kind == Kind::IntKey && intKey != other.intKey)
        return false;
      if (kind == Kind::StringKey && stringKey != other.stringKey)
        return false;
      if (wholeElement || other.wholeElement)
        return true;
      return low < other.low + other.width && other.low < low + width;
    }
    bool operator==(const ElementKey &other) const {
      return container == other.container && kind == other.kind &&
             intKey == other.intKey && stringKey == other.stringKey &&
             low == other.low && width == other.width &&
             wholeElement == other.wholeElement;
    }
    bool operator<(const ElementKey &other) const {
      return std::tie(container.root, container.low, container.width, kind,
                      intKey, stringKey, wholeElement, low, width) <
             std::tie(other.container.root, other.container.low,
                      other.container.width, other.kind, other.intKey,
                      other.stringKey, other.wholeElement, other.low,
                      other.width);
    }
  };
  /// Values and handles of admitted immediate publications.
  static mlir::Value getStoredValue(mlir::Operation *operation) {
    if (auto store = mlir::dyn_cast<sim::SimRefStoreOp>(operation))
      return store.getValue();
    return mlir::cast<sim::SimDriverDriveOp>(operation).getValue();
  }
  static mlir::Value getWriteHandle(mlir::Operation *operation) {
    if (auto store = mlir::dyn_cast<sim::SimRefStoreOp>(operation))
      return store.getReference();
    return mlir::cast<sim::SimDriverDriveOp>(operation).getDriver();
  }
  struct Publication {
    Range output;
    Ranges inputs;
    /// Each output bit depends only on the corresponding source bit, and
    /// `inputs` is exactly that range. The computation may transform values;
    /// this is a lane-dependence fact, not a value-equality certificate.
    std::optional<Range> identity;
  };
  ActivationMemoryAnalysis() = default;
  /// `symbols` resolves callees when `function` is a detached activation
  /// view; it defaults to the function's own parent. Calls of side-effect-free
  /// functions are computations. Activation-local `ref.alloc` slots are private
  /// state: their accesses are neither reads nor writes of the design.
  ActivationMemoryAnalysis(sim::SimFuncOp function,
                           const HandleDataflowAnalysis &handles,
                           unsigned maximumPartitions = 65536,
                           DependencyMode mode = DependencyMode::Accesses,
                           mlir::Operation *symbols = nullptr);
  bool isValid() const { return valid; }
  /// The first operation without a memory summary, when invalid.
  mlir::Operation *getUnsupportedOperation() const { return unsupported; }
  /// Reads whose values may come from before this activation.
  llvm::ArrayRef<Range> getLiveIns() const { return liveIns; }
  /// Incoming bits influencing publications, control decisions or returns.
  /// Available in Inputs and ReachingValues modes, on a closed activation CFG.
  /// Unlike physical live-ins, these follow reaching stores and SSA lanes.
  llvm::ArrayRef<Range> getValueInputs() const { return valueInputs; }
  bool hasInputDependencies() const { return valid && inputDependencies; }
  /// Why precise dependencies were unavailable; empty when the proof succeeds.
  llvm::StringRef getDependencyFailure() const { return dependencyFailure; }
  /// Sparse value nodes, including context proxies and publication sinks.
  unsigned getValueNodeCount() const { return valueNodes; }
  /// Incoming bits influencing final written lanes and returns. Intermediate
  /// publications are still described by getValueInputs()/getPublications().
  /// Using only these final dependencies requires a separate proof that no
  /// observer can distinguish the intermediate transitions.
  llvm::ArrayRef<Range> getFinalInputs() const { return finalInputs; }
  /// The final inputs other than an incoming lane copied unchanged into the
  /// same final lane. This includes every input selecting such a copy.
  llvm::ArrayRef<Range> getFinalStateInputs() const { return finalStateInputs; }
  /// No written lane is a final state input. Each written lane then ends
  /// with either its incoming value or a value of unwritten inputs, chosen by
  /// unwritten inputs, so repeating the activation with unchanged inputs
  /// reproduces its final state. Unlike hasIdempotentStateTransition, this
  /// holds through loops; it is not path-sensitive.
  bool hasIdempotentFinalState() const;
  bool hasValueDependencies() const { return valid && valueDependencies; }
  /// Per-access, per-output-lane dependence. These facts do not authorize
  /// reordering effects, removing sensitivity, or hiding intermediate writes.
  const llvm::DenseMap<mlir::Operation *, llvm::SmallVector<Publication>> &
  getPublications() const {
    return publications;
  }
  llvm::ArrayRef<Range> getMayWrites() const { return mayWrites; }
  /// Ranges definitely assigned on every terminating activation path.
  llvm::ArrayRef<Range> getMustWrites() const { return mustWrites; }
  /// Ranges which may receive more than one write during this activation.
  llvm::ArrayRef<Range> getRepeatedWrites() const { return repeatedWrites; }
  /// Precise container element writes (populated in OrderingAccesses mode).
  llvm::ArrayRef<ElementKey> getElementMayWrites() const {
    return elementMayWrites;
  }
  llvm::ArrayRef<ElementKey> getElementRepeatedWrites() const {
    return elementRepeatedWrites;
  }
  const llvm::DenseMap<mlir::Operation *, llvm::SmallVector<ElementKey>> &
  getElementWrites() const {
    return elementWrites;
  }
  const llvm::DenseSet<uint64_t> &getContainerWriteRoots() const {
    return containerWriteRoots;
  }
  const llvm::DenseMap<mlir::Operation *, Ranges> &getReads() const {
    return reads;
  }
  /// Loads that may also read a private slot, including a selection between
  /// private and canonical references. Slicing must retain their local stores.
  const llvm::DenseSet<mlir::Operation *> &getPrivateReads() const {
    return privateReads;
  }
  /// A store may update private scratch or publish canonical storage. The
  /// input summary accounts for both, but publication slicing cannot erase or
  /// duplicate that store independently of its private consumers.
  bool hasMixedPrivateWrites() const { return mixedPrivateWrites; }
  const llvm::DenseMap<mlir::Operation *, Ranges> &getWrites() const {
    return writes;
  }
  unsigned getPartitionCount() const { return partitions; }
  /// How often the analysis ran a block, a measure of its cost.
  unsigned getBlockVisitCount() const { return blockVisits; }
  /// How often the analysis joined the inputs of a value, for each iteration
  /// of a bounded loop.
  unsigned getValueVisitCount() const { return valueVisits; }
  bool hasCompleteWrites() const;

private:
  bool valid = false;
  mlir::Operation *unsupported = nullptr;
  bool valueDependencies = false;
  bool inputDependencies = false;
  bool mixedPrivateWrites = false;
  unsigned partitions = 0;
  unsigned blockVisits = 0;
  unsigned valueNodes = 0;
  unsigned valueVisits = 0;
  llvm::StringRef dependencyFailure = "not requested";
  Ranges liveIns, valueInputs, finalInputs, finalStateInputs, mayWrites,
      mustWrites, repeatedWrites;
  llvm::SmallVector<ElementKey> elementMayWrites, elementRepeatedWrites;
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<ElementKey>>
      elementWrites;
  llvm::DenseSet<uint64_t> containerWriteRoots;
  llvm::DenseMap<mlir::Operation *, Ranges> reads, writes;
  llvm::DenseSet<mlir::Operation *> privateReads;
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<Publication>>
      publications;
};
} // namespace talos::analysis
#endif
