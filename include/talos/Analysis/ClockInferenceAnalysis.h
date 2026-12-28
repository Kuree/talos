//===- ClockInferenceAnalysis.h - Clock data flow ----------------*- C++
//-*-===//

#ifndef TALOS_ANALYSIS_CLOCKINFERENCEANALYSIS_H
#define TALOS_ANALYSIS_CLOCKINFERENCEANALYSIS_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/NativeStateLayoutAnalysis.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"

namespace mlir {
class ModuleOp;
class Operation;
} // namespace mlir

namespace talos::analysis {

/// A physical state handle and absolute bit offset. Descriptor aliases share
/// this identity, so a second writer cannot hide behind a port projection.
using ClockBit = std::pair<uint32_t, uint64_t>;

/// Finite-height clock lattice: bottom, a constant or exact periodic waveform,
/// a tick-driven waveform, and unknown (top). TickDriven proves at most one
/// update per source tick; it does not promise a periodic output waveform.
struct ClockFact {
  enum class Kind { Bottom, Constant, Periodic, TickDriven, Unknown };
  Kind kind = Kind::Bottom;
  ClockBit source{};
  uint64_t period = 0;
  uint8_t constant = 0; // value bit | (unknown bit << 1)
  /// A Periodic waveform that is the complement of `source`'s.
  bool inverted = false;

  bool operator==(const ClockFact &other) const;
  static ClockFact join(ClockFact lhs, ClockFact rhs);
  bool hasTickBound() const {
    return kind == Kind::Periodic || kind == Kind::TickDriven;
  }
};

/// The bit that a chain of exclusive pure copies makes a clock bit follow,
/// and whether an odd number of the copies complement it.
struct ClockOrigin {
  ClockBit bit{};
  bool inverted = false;
};

struct PeriodicClockSeed {
  ClockBit bit;
  mlir::Operation *writer;
  uint64_t period;
};

/// Physical writers used by the clock proof, before restricting it to
/// single-bit waveforms. A null update means that the write cannot be
/// attributed to an ordinary store, drive or same-slot NBA in the CFG.
struct ClockWriter {
  mlir::Operation *owner;
  uint64_t low, width;
  mlir::Operation *update = nullptr;
};

struct ClockWriterIndex {
  llvm::DenseMap<uint32_t, llvm::SmallVector<ClockWriter>> byHandle;
  bool unknownWriter = false;
};

struct ClockInferenceResult {
  llvm::DenseMap<ClockBit, ClockFact> waveforms;
  /// Sources whose other writers finish in the initial time slot. This
  /// weaker proof cannot establish the number of changes in that slot.
  llvm::DenseSet<ClockBit> exclusiveAfterStartup;
};

/// Immutable inference result. Physical writer coverage is checked before
/// monotone propagation through the signal graph. A dense forward CFG lattice
/// bounds writes between suspension points, including joins and zero-time
/// loops, instead of assuming that a clocked process executes only once.
class ClockInferenceAnalysis {
public:
  ClockInferenceAnalysis(mlir::ModuleOp module,
                         const NativeStateLayoutAnalysis &layout,
                         mlir::ArrayRef<PeriodicClockSeed> seeds,
                         ClockWriterIndex *writerIndex = nullptr);

  ClockFact lookup(ClockBit bit) const;
  /// Follows pure copies independently of any seed. A bit without an
  /// exclusive pure-copy writer is its own origin.
  ClockOrigin getOrigin(ClockBit bit) const;
  /// The bit an exclusive, edge-exact pure copy writes `bit` from, if any.
  std::optional<ClockOrigin> getCopySource(ClockBit bit) const;
  /// The physical clock bit a one-bit, constant-address handle denotes.
  std::optional<ClockBit> getBit(const HandleFact &fact) const;
  const llvm::DenseMap<ClockBit, ClockFact> &getFacts() const {
    return result.waveforms;
  }
  const ClockInferenceResult &getResult() const { return result; }
  unsigned getCopyCount() const { return copyCount; }
  unsigned getCadenceCount() const { return cadenceCount; }

private:
  const NativeStateLayoutAnalysis &layout;
  llvm::SmallVector<const NativeStateLayoutAnalysis::Bound *> boundsByOffset;
  llvm::DenseMap<ClockBit, ClockOrigin> copies;
  ClockInferenceResult result;
  unsigned copyCount = 0;
  unsigned cadenceCount = 0;
};

/// The physical state bit at which the storage that `reference` denotes in
/// `function` begins, if that is fixed when the design is compiled.
std::optional<ClockBit> getPhysicalBit(sim::SimFuncOp function,
                                       mlir::Value reference,
                                       const NativeStateLayoutAnalysis &layout);

} // namespace talos::analysis

#endif
