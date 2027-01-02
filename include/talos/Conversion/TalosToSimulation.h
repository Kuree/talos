//===- TalosToSimulation.h - Semantic to executable sim ----*- C++ -*-===//

#ifndef TALOS_CONVERSION_TALOSTOSIMULATION_H
#define TALOS_CONVERSION_TALOSTOSIMULATION_H

#include "talos/Conversion/Passes.h"

#include "mlir/IR/Location.h"
#include "mlir/IR/Types.h"
#include "mlir/Pass/PassOptions.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <memory>
#include <string>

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

/// Shared options for the `lower-talos-to-sim` pipeline used by both the
/// driver and `talos-opt`.
struct TalosToSimulationPipelineOptions
    : mlir::PassPipelineOptions<TalosToSimulationPipelineOptions> {
  Option<bool> upf{*this, "upf", llvm::cl::desc("elaborate UPF power intent"),
                   llvm::cl::init(false)};
  Option<unsigned> workers{*this, "workers",
                           llvm::cl::desc("number of generated worker lanes"),
                           llvm::cl::init(1)};
  Option<std::string> vpi{
      *this, "vpi", llvm::cl::desc("VPI visibility mode: off, read, or full"),
      llvm::cl::init("off")};
  Option<bool> instrumentVPIFrames{
      *this, "instrument-vpi-frames",
      llvm::cl::desc(
          "enable source frame probes while bridge coverage is developed"),
      llvm::cl::init(false)};
  Option<unsigned> optLevel{*this, "opt-level",
                            llvm::cl::desc("optimization level from 0 to 3"),
                            llvm::cl::init(3)};
  Option<bool> earlySymbolDCE{
      *this, "early-symbol-dce",
      llvm::cl::desc("prune unreachable prepared symbols before unit lowering"),
      llvm::cl::init(true)};
  Option<std::string> staticSpecialization{
      *this, "static-specialization",
      llvm::cl::desc("static state/NBA specialization: auto, off, or on"),
      llvm::cl::init("auto")};
  Option<std::string> clockedKernels{
      *this, "clocked-kernels",
      llvm::cl::desc("clocked kernels: off, immediate, or deferred"),
      llvm::cl::init("deferred")};
  Option<bool> observedKernels{
      *this, "observed-kernels",
      llvm::cl::desc(
          "resume each clock edge's Observed waiters as one process"),
      llvm::cl::init(true)};
  Option<std::string> forwardCopies{
      *this, "forward-copies",
      llvm::cl::desc("substitute single-driver continuous assignments into "
                     "their readers: on, off, or census"),
      llvm::cl::init("on")};
  Option<bool> evalHandoffs{
      *this, "eval-handoffs",
      llvm::cl::desc("give processes with Active handoffs eval bodies"),
      llvm::cl::init(true)};
  Option<bool> pruneVPIInventory{
      *this, "prune-vpi-inventory",
      llvm::cl::desc("with VPI off, erase reflection inventory only a design "
                     "database reads"),
      llvm::cl::init(false)};
  Option<bool> closedModel{
      *this, "closed-model",
      llvm::cl::desc("authorize closed-world proofs assuming all model "
                     "mutation is visible"),
      llvm::cl::init(false)};
  Option<bool> bytecode{
      *this, "bytecode",
      llvm::cl::desc("favor direct stores for repeated part writes"),
      llvm::cl::init(false)};
  Option<bool> evalSchedule{
      *this, "eval-schedule",
      llvm::cl::desc("target the eval schedule when choosing lowering shapes"),
      llvm::cl::init(false)};
};

/// Populate a module pass manager with the serial/parallel/serial lowering.
void buildTalosToSimulationPipeline(
    mlir::OpPassManager &manager,
    const TalosToSimulationPipelineOptions &options);
void buildTalosToSimulationPipeline(mlir::OpPassManager &manager);
void buildTalosToSimulationPipeline(mlir::OpPassManager &manager,
                                    uint32_t workers, llvm::StringRef vpiMode);
void buildTalosToSimulationPipeline(mlir::OpPassManager &manager,
                                    uint32_t workers, llvm::StringRef vpiMode,
                                    uint32_t optLevel);

/// Register the aggregate serial/parallel/serial lowering pipeline.
void registerTalosToSimulationPipeline();

/// Register talos-sim-prepare: talos-sim-prepare-inventory, then
/// talos-sim-prepare-design, with the options of both.
void registerTalosSimPreparePipeline();

} // namespace talos

#endif // TALOS_CONVERSION_TALOSTOSIMULATION_H
