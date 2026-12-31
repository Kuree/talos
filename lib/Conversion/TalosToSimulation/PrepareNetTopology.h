//===- PrepareNetTopology.h - Net connection and driver planning -*- C++
//-*-===//
//
// Private net-topology materialization interface for semantic preparation.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARENETTOPOLOGY_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARENETTOPOLOGY_H

#include "HighZMasks.h"
#include "PrepareTopology.h"

#include "mlir/IR/Builders.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringMap.h"

namespace talos::simlowering {

struct DriverInfo {
  std::string path;
  DescriptorInfo descriptor;
  std::optional<uint64_t> nodeId;
  uint64_t drivenLow;
  uint64_t drivenWidth;
  /// For conditional gates and drivers with z bits, identifies the
  /// polarity-specific low/high driver.
  std::optional<unsigned> strengthBank{};
  /// Exact primitive output assignment occurrence, independent of net aliasing.
  mlir::Operation *primitiveTerminalSource = nullptr;
  /// The bits of the net that the target of a continuous driver names, as
  /// offset and width, within the driven ones; null when not known.
  std::optional<std::pair<uint64_t, uint64_t>> reachable{};
};

/// The bits of a net by the name that the source uses: the names of a collapsed
/// net belong to different modules.
struct NamedNetBits {
  std::string path;
  uint64_t low;
};

/// What joins the names of nets, and the switches at them.
struct NetNameTopology {
  struct Join {
    NamedNetBits lhs, rhs;
    uint64_t width;
  };
  /// A terminal of a switch at a net. The control number is that of the
  /// bytecode image. A MOS switch only reads its input and does not drive it
  /// (28.7).
  struct SwitchTerminal {
    NamedNetBits bits;
    uint64_t width;
    uint64_t control;
    bool drives;
    /// True for a bidirectional switch terminal or the input of a MOS switch.
    bool reads = true;
    /// Enclosing module instance body of the switch primitive.
    mlir::Operation *module = nullptr;
    /// The input port that receives the drive through this connection.
    mlir::Operation *load = nullptr;
  };
  /// Bits of a net at an input port that has an interconnect delay. The port's
  /// own net has its bit `low` from there.
  struct Load {
    mlir::Operation *connection;
    uint64_t low;
    NamedNetBits source;
    uint64_t width;
  };
  llvm::SmallVector<Join> joins;
  llvm::SmallVector<SwitchTerminal> terminals;
  llvm::SmallVector<Load> loads;
};

/// Bits of a driver, or the terminal bits of a switch at a net, that are at a
/// module path output inside the module.
struct NetPathSource {
  DescriptorInfo descriptor;
  /// The control number of a switch, or 0.
  uint64_t control = 0;
  uint64_t low = 0;
  uint64_t outputLow = 0;
  uint64_t width = 0;
};

using ContinuousDriverMap =
    llvm::DenseMap<mlir::Operation *, mlir::SmallVector<DriverInfo>>;

/// Whether `unit` is a bidirectional switch (IEEE 1800-2023 28.8).
bool isPassSwitch(mlir::Operation *unit);
/// Whether `unit` is a MOS switch, also a CMOS one (IEEE 1800-2023 28.7, 28.9).
bool isMosSwitch(mlir::Operation *unit);

/// Materialize static net connections and immutable driver descriptors.
mlir::FailureOr<ContinuousDriverMap> materializeNetTopology(
    mlir::SmallVectorImpl<mlir::Operation *> &sourceUnits,
    const PreparedPortAliases &ports,
    mlir::ArrayRef<ir::SVSystemTimingCheckSymbolOp> delayedSignalCopies,
    const llvm::StringMap<mlir::Operation *> &semanticSymbols,
    llvm::StringMap<DescriptorInfo> &descriptors,
    const PreparedScopeDeclarations &scopes, HighZMasks &highZMasks,
    mlir::OpBuilder &builder, NetNameTopology *names = nullptr,
    const llvm::DenseSet<uint64_t> *timingPathOutputNets = nullptr);

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPARENETTOPOLOGY_H
