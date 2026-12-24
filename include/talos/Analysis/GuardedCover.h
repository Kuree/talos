//===- GuardedCover.h - State a guarded copy may assume known -*- C++ -*-===//
#ifndef TALOS_ANALYSIS_GUARDEDCOVER_H
#define TALOS_ANALYSIS_GUARDEDCOVER_H

#include "talos/Analysis/AccessFootprintAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

namespace talos::analysis {

/// The canonical state bits whose unknown planes the guard of a two-state copy
/// tested before it selected that copy.
///
/// In such a copy a value is known only if it is
///  (a) read from covered state: the guard tested all bits that the read can
///      reach, AND every write to them between the guard and the read, on every
///      path, is proven to write a known value,
///  (b) computed from such values alone, or
///  (c) two-state by its type.
/// That a root never becomes X/Z once every inductive root is known is no
/// reason: some of those roots may hold X/Z when the copy is entered. Every
/// client takes (a) from this list, and a copy without a list covers nothing
/// (IEEE 1800-2023 6.3.1, 6.8).
///
/// The list states the first half of (a) alone, as writes depend on the body.
/// StateDomainAnalysis::computeGuarded() adds the second half and is the only
/// place that decides (a). It holds for each access and each kind of cover: a
/// guard that follows the path of the copy tests what the state held on entry,
/// not what the path writes. A guard that also tests written values has to
/// name the accesses it does that for before one of them may be exempt.
///
/// The list names roots and bits of roots, not operations or addresses. It
/// stays valid when a body is cloned, its reads are merged, split or moved, or
/// their indexes are rewritten.
class GuardedCover {
public:
  struct Range {
    schedule::ComputeResourceKind resource;
    uint64_t descriptor, low, width;
  };
  GuardedCover() = default;
  explicit GuardedCover(llvm::ArrayRef<Range> ranges);

  /// The bits known when the copy is entered. Stores may leave their unknown
  /// planes alone.
  static GuardedCover getState(sim::SimFuncOp function);
  /// The bits that every read and store of the copy finds known on entry where
  /// the taken path executes it: a path predicate followed that path and tested
  /// each of them. Where no access executes, the bits may hold X/Z. A write in
  /// the copy ends this cover as it ends the other one.
  static GuardedCover getPathState(sim::SimFuncOp function);
  static void setState(sim::SimFuncOp function, const GuardedCover &cover);
  static void setPathState(sim::SimFuncOp function, const GuardedCover &cover);

  bool empty() const { return roots.empty(); }
  bool contains(schedule::ComputeResourceKind resource, uint64_t descriptor,
                uint64_t low, uint64_t width) const;
  /// Whether all bits `access` can reach through `reference` are covered.
  /// `footprints` may refine the hull of a dynamic selection.
  bool contains(mlir::Operation *access, mlir::Value reference,
                const HandleDataflowResult &handles,
                const AccessFootprintAnalysis *footprints) const;
  void intersect(const GuardedCover &other);
  bool operator==(const GuardedCover &other) const {
    return getRanges() == other.getRanges();
  }

private:
  using Interval = std::pair<uint64_t, uint64_t>; // low, end
  using Key = std::pair<unsigned, uint64_t>;
  static GuardedCover decode(mlir::DenseI64ArrayAttr encoded);
  mlir::DenseI64ArrayAttr encode(mlir::MLIRContext *context) const;
  llvm::SmallVector<std::array<uint64_t, 4>> getRanges() const;
  /// Sorted, disjoint and not adjacent.
  llvm::DenseMap<Key, llvm::SmallVector<Interval, 2>> roots;
};

} // namespace talos::analysis
#endif
