//===- TalosToSimulation.h - Semantic to executable sim ----*- C++ -*-===//

#ifndef TALOS_CONVERSION_TALOSTOSIMULATION_H
#define TALOS_CONVERSION_TALOSTOSIMULATION_H

#include "talos/Conversion/Passes.h"

#include "mlir/IR/Location.h"
#include "mlir/IR/Types.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <memory>

namespace mlir {
class OpPassManager;
class Pass;
} // namespace mlir

namespace talos {

namespace simlowering {
/// Whether any of the static variables, including the implicit result, can
/// supply bits from a previous invocation (13.4.1, 13.4.2).
bool readsRetainedStorage(mlir::Operation *function,
                          llvm::ArrayRef<mlir::Operation *> variables,
                          mlir::Operation *result);
} // namespace simlowering

/// Canonical C ABI categories supported by the DPI import boundary.
/// Keep these values in sync with dpi::ABIKind; they are serialized into
/// bytecode signature metadata and are therefore part of the internal ABI.
enum class DPIABIKind : uint32_t {
  Bit = 0,
  Logic = 1,
  Byte = 2,
  ShortInt = 3,
  Int = 4,
  LongInt = 5,
  BitVector = 6,
  LogicVector = 7,
  String = 8,
  Chandle = 9,
  ShortReal = 10,
  Real = 11,
  OpenArray = 12,
  UnpackedAggregate = 13,
};

struct DPIABIType {
  DPIABIKind kind;
  uint32_t width;
  bool fourState;
  bool isSigned;

  bool isVector() const {
    return kind == DPIABIKind::BitVector || kind == DPIABIKind::LogicVector;
  }

  bool isIndirect() const {
    return isVector() || kind == DPIABIKind::OpenArray ||
           kind == DPIABIKind::UnpackedAggregate;
  }
};

/// Classify a source-semantic type for the DPI-C ABI. Diagnostics are
/// emitted at `location` for unsupported categories.
mlir::FailureOr<DPIABIType> classifyDPIABIType(mlir::Type type,
                                               mlir::Location location);

/// Exact scalar/vector typedef spelling used by generated DPI headers.
llvm::StringRef getDPICTypeSpelling(const DPIABIType &type);

/// Populate a module pass manager with the serial/parallel/serial lowering.
void buildTalosToSimulationPipeline(mlir::OpPassManager &manager);

/// Populate the lowering pipeline with explicit simulation configuration.
void buildTalosToSimulationPipeline(mlir::OpPassManager &manager,
                                    uint32_t workers, llvm::StringRef vpiMode);

/// Populate the lowering pipeline with explicit simulation and optimization
/// configuration. `optLevel` is in the inclusive range 0 through 3.
void buildTalosToSimulationPipeline(mlir::OpPassManager &manager,
                                    uint32_t workers, llvm::StringRef vpiMode,
                                    uint32_t optLevel);

/// Populate the lowering pipeline with explicit static-state specialization.
/// `staticSpecialization` is auto, off, or on. Auto enables the pass at O2/O3.
/// `clockedKernels` is off, immediate, or deferred (see
/// talos-sim-fuse-clocked-kernels); kernels form at O1 and above.
/// `forwardCopies` is on, off, or census (see
/// talos-sim-forward-copy-processes); it runs at O1 and above with VPI off.
/// `enableUPF` includes power-intent elaboration, which the driver requests
/// when given UPF. `pruneVPIInventory` erases, with VPI off, the inventory only
/// a design database reads (see talos-sim-prune-vpi-inventory).
/// `closedModel` authorizes source proofs that rely on all model mutation
/// being inventoried; object and reusable IR emission must leave it false.
/// `observedKernels` resumes the Observed waiters of each clock edge, such as
/// concurrent assertions, as one process at O1 and above with VPI off (see
/// talos-sim-fuse-observed-processes). `evalHandoffs` gives processes with
/// compiler-selected Active handoffs eval bodies with VPI off (see
/// talos-sim-materialize-compute-fusion); otherwise the runtime runs them.
/// `bytecode` favors direct stores for repeated part writes. `evalSchedule`
/// says that the design is expected to get the eval schedule, which only
/// decides what is fast.
void buildTalosToSimulationPipeline(
    mlir::OpPassManager &manager, uint32_t workers, llvm::StringRef vpiMode,
    uint32_t optLevel, llvm::StringRef staticSpecialization,
    bool earlySymbolDCE = true, llvm::StringRef clockedKernels = "deferred",
    llvm::StringRef forwardCopies = "on", bool enableUPF = false,
    bool pruneVPIInventory = false, bool closedModel = false,
    bool observedKernels = true, bool evalHandoffs = true,
    bool bytecode = false, bool evalSchedule = false);

/// Register the aggregate serial/parallel/serial lowering pipeline.
void registerTalosToSimulationPipeline();

/// Register talos-sim-prepare: talos-sim-prepare-inventory, then
/// talos-sim-prepare-design, with the options of both.
void registerTalosSimPreparePipeline();

} // namespace talos

#endif // TALOS_CONVERSION_TALOSTOSIMULATION_H
