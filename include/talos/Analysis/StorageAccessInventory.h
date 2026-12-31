//===- StorageAccessInventory.h - Who uses which variable -------*- C++ -*-===//

#ifndef TALOS_ANALYSIS_STORAGEACCESSINVENTORY_H
#define TALOS_ANALYSIS_STORAGEACCESSINVENTORY_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/OverlapIndex.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include <optional>

namespace talos::analysis {

/// One index of a design: the processes that the root initializer starts
/// exactly once, and for each variable the operations that may write it or wait
/// for it. A reference that the analysis cannot resolve makes the whole index
/// unknown, so that no client can miss an access.
class StorageAccessInventory {
public:
  /// An operation, and the bits of the variable that its operand refers to.
  using Access = std::pair<mlir::Operation *, HandleFact>;

  StorageAccessInventory(sim::SimDesignOp design,
                         const HandleDataflowAnalysis &handles);

  /// Whether the index is complete for writes.
  bool isValid() const { return valid; }
  sim::SimFuncOp getRoot() const { return root; }
  /// The variable with this descriptor.
  sim::SimStorageDeclOp getDeclaration(uint64_t descriptor) const {
    return declarations.lookup(descriptor);
  }
  /// The only spawn of a process, on every path through the root initializer.
  sim::SimSpawnOp getInstance(sim::SimFuncOp function) const {
    return instances.lookup(function);
  }
  /// Whether each handle that the only spawn passes to the process is the one
  /// that the process expects.
  bool hasMatchingBindings(sim::SimFuncOp function) const;
  /// The facts of the handles of a function.
  const HandleFacts &getFacts(sim::SimFuncOp function) const {
    return facts.find(function)->second;
  }
  /// Whether an operation for which `own` is false may write some of the bits
  /// after the processes have started.
  bool hasOtherWriter(uint64_t descriptor, uint64_t low, uint64_t width,
                      llvm::function_ref<bool(mlir::Operation *)> own) const;
  /// Whether a write can change only bits in the given range, and no write
  /// changes bits on both sides of it. The two sides then never change in one
  /// write, so a wait for each costs no more than one wait for both, and a
  /// change between them wakes neither.
  bool isWrittenApart(uint64_t descriptor, uint64_t low, uint64_t width) const;
  /// The waits for a change of the variable, by processes.
  llvm::ArrayRef<Access> getChangeWaits(uint64_t descriptor) const {
    auto found = changeWaits.find(descriptor);
    return found == changeWaits.end() ? llvm::ArrayRef<Access>()
                                      : llvm::ArrayRef<Access>(found->second);
  }
  /// Whether something other than those waits and plain reads by processes may
  /// see a value of the variable that is overwritten in the same run.
  bool hasOtherObserver(uint64_t descriptor) const {
    return unknownObserver || observed.contains(descriptor);
  }
  /// The number of operations that refer to the net driver.
  unsigned getDriverHandleCount(uint64_t driver) const {
    return driverHandles.lookup(driver);
  }

private:
  bool valid = false;
  bool unknownObserver = false;
  sim::SimFuncOp root;
  llvm::DenseMap<uint64_t, sim::SimStorageDeclOp> declarations;
  llvm::DenseMap<mlir::Operation *, sim::SimSpawnOp> instances;
  llvm::DenseMap<mlir::Operation *, HandleFacts> facts;
  /// The writes that can happen after the processes have started.
  llvm::DenseMap<uint64_t, OverlapIndex<mlir::Operation *>> writers;
  llvm::DenseMap<uint64_t, llvm::SmallVector<Access>> changeWaits;
  llvm::DenseSet<uint64_t> observed;
  llvm::DenseMap<uint64_t, unsigned> driverHandles;
};

} // namespace talos::analysis
#endif // TALOS_ANALYSIS_STORAGEACCESSINVENTORY_H
