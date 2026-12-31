//===- BytecodeEncoder.h - Private design bytecode encoder ------*- C++ -*-===//
//
// Private interface shared by the semantic instruction-selection groups.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODEENCODER_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODEENCODER_H

#include "BytecodeEncoding.h"
#include "BytecodePlan.h"
#include "talos/Conversion/SimulationToBytecode.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace llvm {
class DataLayout;
}

namespace talos::bytecode {

class Encoder {
public:
  Encoder(sim::SimDesignOp design, const SimulationBytecodeOptions &options,
          const llvm::DataLayout &dataLayout);

  mlir::FailureOr<EncodedSimulationDesign> encode();

private:
  struct ClassMethodDispatch {
    uint64_t ownerID = 0;
    uint64_t interfaceOrdinal = UINT64_MAX;
    bool isInterface = false;
  };

  mlir::LogicalResult prepareStaticSpecializationSites();
  mlir::LogicalResult prepareClassLayouts();
  void prepareNativeMethodCalls();
  mlir::FailureOr<uint64_t> classID(mlir::SymbolRefAttr symbol,
                                    mlir::Operation *anchor) const;
  mlir::LogicalResult planTwoStateRegisters();
  mlir::FailureOr<Layout> getValueLayout(mlir::Value value) const;
  mlir::LogicalResult planFunctions();
  mlir::LogicalResult planScheduleRanks();

  uint32_t reg(const FunctionPlan &plan, mlir::Value value) const;
  uint32_t temporary(FunctionPlan &plan, mlir::Type type);
  uint32_t temporaryLike(FunctionPlan &plan, mlir::Type type,
                         mlir::Value model);
  mlir::LogicalResult normalizeAggregateRegister(FunctionPlan &plan,
                                                 mlir::Value value);
  uint64_t addConstant(const Layout &layout, const llvm::APInt &value,
                       const llvm::APInt *unknown = nullptr);
  uint64_t addZeroConstant(const Layout &layout);
  uint64_t addRawConstant(llvm::ArrayRef<uint8_t> bytes);
  uint64_t addBytesConstant(llvm::ArrayRef<uint8_t> bytes);
  // Content interning (two-tier B4): the constants, operand runs and sites
  // that instances of one definition use are equal, so interning them makes
  // equal instances encode byte-identical bodies the image shares. Each takes
  // the start of the run just appended and returns the canonical start,
  // dropping the new copy when an equal run exists.
  uint64_t internConstant(uint64_t first);
  uint32_t internOperandRun(uint64_t first);
  uint32_t addIntrinsicSite(const IntrinsicSite &site);

  uint32_t addIntrinsicSignature(uint32_t id, uint32_t inputCount,
                                 uint32_t outputCount, uint32_t flags = 0);
  mlir::LogicalResult emitIntrinsicRegisters(FunctionPlan &plan, uint32_t id,
                                             llvm::ArrayRef<uint32_t> inputs,
                                             llvm::ArrayRef<uint32_t> outputs,
                                             uint32_t flags = 0);
  mlir::LogicalResult emitIntrinsic(FunctionPlan &plan, uint32_t id,
                                    llvm::ArrayRef<mlir::Value> inputs,
                                    llvm::ArrayRef<mlir::Value> outputs,
                                    uint32_t flags = 0);
  uint32_t emitBytesConstant(FunctionPlan &plan, llvm::ArrayRef<uint8_t> bytes);
  uint32_t emitU64Constant(FunctionPlan &plan, uint64_t value);
  template <typename Op>
  uint32_t emitOutputFormatMetadata(FunctionPlan &plan, Op op);

  mlir::LogicalResult encodeClassDirectCall(FunctionPlan &plan,
                                            sim::SimClassDirectCallOp call);
  bool encodeNativeDirectCall(FunctionPlan &plan, llvm::StringRef callee,
                              mlir::ValueRange arguments,
                              mlir::ValueRange results, uint32_t firstInputs,
                              uint32_t firstOutputs,
                              std::optional<uint64_t> continuation = {});
  mlir::LogicalResult encodeClassVirtualCall(FunctionPlan &plan,
                                             sim::SimClassVirtualCallOp call);
  std::optional<uint32_t>
  encodeNativeMethodSite(FunctionPlan &plan, mlir::ValueRange arguments,
                         mlir::ValueRange results, uint32_t firstOutputs,
                         std::optional<uint64_t> continuation = {});
  mlir::LogicalResult
  encodeClassVirtualTaskCall(FunctionPlan &plan,
                             sim::SimClassVirtualTaskCallOp call);
  std::optional<mlir::LogicalResult>
  encodeClassOperation(FunctionPlan &plan, mlir::Operation *operation);
  mlir::LogicalResult encodeStringOutputFormat(FunctionPlan &plan,
                                               sim::SimStringOutputFormatOp op);
  mlir::LogicalResult encodeDisplay(FunctionPlan &plan, sim::SimDisplayOp op);
  uint64_t emit(Instruction instruction);
  std::pair<uint64_t, uint64_t> addMap(FunctionPlan &destinationPlan,
                                       mlir::ValueRange destination,
                                       FunctionPlan &sourcePlan,
                                       mlir::ValueRange source);
  std::pair<uint64_t, uint64_t>
  addRegistersMap(llvm::ArrayRef<uint32_t> destinations,
                  FunctionPlan &sourcePlan, mlir::ValueRange source);

  mlir::LogicalResult encodeFunctions();
  static bool mayCollect(mlir::Operation *operation);
  void emitDeadManagedClears(FunctionPlan &plan,
                             llvm::ArrayRef<uint32_t> registers);
  mlir::LogicalResult emitContinuationEntries(FunctionPlan &plan);
  mlir::LogicalResult encodeContinuationOrdinals(FunctionPlan &plan);
  mlir::LogicalResult emitConstant(FunctionPlan &plan, mlir::Value result,
                                   const llvm::APInt &value,
                                   const llvm::APInt *unknown = nullptr);

  mlir::LogicalResult encodeOperation(FunctionPlan &plan,
                                      mlir::Operation *operation);
  std::optional<mlir::LogicalResult>
  encodeArithmeticOperation(FunctionPlan &plan, mlir::Operation *operation);
  std::optional<mlir::LogicalResult>
  encodeContainerOperation(FunctionPlan &plan, mlir::Operation *operation);
  std::optional<mlir::LogicalResult>
  encodeCoverageOperation(FunctionPlan &plan, mlir::Operation *operation);
  std::optional<mlir::LogicalResult>
  encodeManagedReferenceOperation(FunctionPlan &plan,
                                  mlir::Operation *operation);
  std::optional<mlir::LogicalResult>
  encodeStringOperation(FunctionPlan &plan, mlir::Operation *operation);
  std::optional<mlir::LogicalResult>
  encodeStateOperation(FunctionPlan &plan, mlir::Operation *operation);
  /// Emit a driver store, marked to go through its gate's inertial site for
  /// a drive with a VPI delay site (`vpi_delay_site`).
  mlir::LogicalResult emitDrive(FunctionPlan &plan, mlir::Operation *drive,
                                Instruction store);
  std::optional<mlir::LogicalResult>
  encodeSuspensionOperation(FunctionPlan &plan, mlir::Operation *operation);
  mlir::LogicalResult encodeCall(FunctionPlan &plan, sim::SimCallOp call);
  mlir::LogicalResult encodeTaskCall(FunctionPlan &plan,
                                     sim::SimTaskCallOp call);
  mlir::LogicalResult encodeDPICall(FunctionPlan &plan, sim::SimDPICallOp call);
  mlir::LogicalResult encodeReturn(FunctionPlan &plan, sim::SimReturnOp op);

  mlir::LogicalResult encodeLogicBinary(FunctionPlan &plan,
                                        sim::SimLogicBinaryOp op);
  mlir::LogicalResult encodeLogicPower(FunctionPlan &plan,
                                       sim::SimLogicPowerOp op);
  mlir::LogicalResult encodeLogicCompare(FunctionPlan &plan,
                                         sim::SimLogicCompareOp op);
  mlir::LogicalResult encodeConcat(FunctionPlan &plan,
                                   sim::SimLogicConcatOp op);
  mlir::LogicalResult encodeReplicate(FunctionPlan &plan,
                                      sim::SimLogicReplicateOp op);
  mlir::LogicalResult encodeAggregateSplat(FunctionPlan &plan,
                                           sim::SimAggregateSplatOp op);
  mlir::LogicalResult encodeArrayCompare(FunctionPlan &plan,
                                         sim::SimArrayCompareOp op);
  uint32_t aggregateInputRegister(FunctionPlan &plan, mlir::Value value);
  mlir::LogicalResult
  encodeAggregateExtractTo(FunctionPlan &plan, mlir::Value result,
                           mlir::Value input, uint32_t dynamicOffset,
                           uint64_t staticOffset, mlir::Operation *anchor);
  mlir::FailureOr<uint32_t> encodeArrayOffset(FunctionPlan &plan,
                                              mlir::Type array,
                                              mlir::Value indexValue,
                                              mlir::Operation *anchor);
  mlir::LogicalResult encodeArrayExtract(FunctionPlan &plan,
                                         sim::SimArrayDynExtractOp op);
  mlir::LogicalResult encodeArrayInsert(FunctionPlan &plan,
                                        sim::SimArrayDynInsertOp op);
  mlir::LogicalResult encodeUnionConstruct(FunctionPlan &plan,
                                           sim::SimUnionConstructOp op);
  mlir::LogicalResult encodeUnionIsActive(FunctionPlan &plan,
                                          sim::SimUnionIsActiveOp op);
  mlir::LogicalResult
  encodeHandle(FunctionPlan &plan, mlir::Value result, uint64_t id,
               const llvm::DenseMap<uint64_t, uint64_t> &offsets,
               talos_rt_descriptor_kind kind);
  mlir::LogicalResult encodeHandleOffsetRegister(FunctionPlan &plan,
                                                 mlir::Value result,
                                                 mlir::Value input,
                                                 uint64_t offset,
                                                 uint32_t dynamic);
  mlir::LogicalResult encodeHandleOffset(FunctionPlan &plan, mlir::Value result,
                                         mlir::Value input, uint64_t offset,
                                         mlir::Value dynamic);
  mlir::LogicalResult encodeSubelementView(FunctionPlan &plan,
                                           mlir::Value result,
                                           mlir::Value input,
                                           llvm::ArrayRef<int64_t> indices,
                                           mlir::Operation *anchor);
  mlir::LogicalResult encodeArrayView(FunctionPlan &plan, mlir::Value result,
                                      mlir::Value input, mlir::Value index,
                                      mlir::Operation *anchor);

  void emitFrameTransfer(FunctionPlan &plan, uint16_t opcode, mlir::Value value,
                         uint64_t offset, uint32_t transferSize = 0,
                         uint64_t secondaryOffset = UINT64_MAX);
  mlir::LogicalResult encodeObserverWait(FunctionPlan &plan,
                                         sim::SimSuspendObserveOp operation);
  mlir::LogicalResult
  encodeWait(FunctionPlan &plan, mlir::Operation *operation,
             mlir::ValueRange continuationOperands, talos_rt_suspend_kind kind,
             talos_rt_wait_flags flags, llvm::ArrayRef<uint32_t> edges,
             llvm::ArrayRef<mlir::Value> watched, mlir::Value delay = {},
             uint64_t payload = 0, uint64_t auxiliary = 0);

  uint32_t getVPIProfile();
  /// The design database profile (TALOS_RT_DESIGN_PROFILE_*) of this design.
  uint32_t vpiProfile = 0;
  bool retainContinuousHistory = true;
  llvm::SmallVector<uint8_t> serializeBytecode();
  llvm::SmallVector<uint8_t>
  serializeDatabase(uint32_t profile, bool includeStatements,
                    const llvm::DenseSet<uint64_t> &exportWrittenStorage = {},
                    const llvm::DenseSet<uint64_t> &exportWrittenNets = {});

  sim::SimDesignOp design;
  SimulationBytecodeOptions options;
  const llvm::DataLayout &dataLayout;
  StateLayout state;
  llvm::DenseSet<mlir::Value> twoStateLogicRegisters;
  llvm::DenseSet<uint64_t> staticNBASites;
  /// The site index of each drive of a VPI-writable gate without delays
  /// (sim::buildVPIGateSiteTable).
  llvm::DenseMap<mlir::Operation *, uint32_t> vpiGateSiteOfDrive;
  llvm::SmallVector<FunctionPlan, 0> plans;
  llvm::StringMap<uint32_t> indices;
  llvm::StringMap<uint64_t> classIDs;
  llvm::StringMap<uint64_t> classFieldOffsets;
  llvm::StringMap<ClassMethodDispatch> classMethodDispatch;
  llvm::DenseSet<uint64_t> bytecodeOnlyMethodSignatures;
  llvm::DenseMap<uint64_t, llvm::SmallVector<sim::SimClassMethodDeclOp>>
      nativeTaskFamilies;
  llvm::StringMap<sim::SimClassMethodDeclOp> methodImplementations;
  llvm::StringSet<> bytecodeOnlyMethodBodies;
  llvm::DenseSet<uint32_t> nativeMethodCallees;
  llvm::DenseSet<uint32_t> nativeTaskCallees;
  llvm::StringMap<sim::SimFuncOp> externalFunctions;
  llvm::DenseMap<uint32_t, std::string> importSymbols;
  llvm::SmallVector<Instruction> instructions;
  llvm::SmallVector<OperandMap> operandMaps;
  llvm::SmallVector<uint8_t> constants;
  uint32_t nextSyntheticRead = UINT32_MAX;
  llvm::DenseMap<uint64_t, uint64_t> zeroConstants;
  llvm::SmallVector<IntrinsicSignature> intrinsicSignatures;
  llvm::DenseMap<std::pair<uint64_t, uint64_t>, uint32_t>
      intrinsicSignatureIndices;
  llvm::SmallVector<IntrinsicSite> intrinsicSites;
  // Interning indices: content hash -> {start, size} of each distinct run.
  llvm::DenseMap<uint64_t, llvm::SmallVector<std::pair<uint64_t, uint64_t>, 1>>
      constantRuns, operandRuns;
  llvm::DenseMap<std::pair<uint64_t, uint64_t>, uint32_t> siteIndices;
  llvm::SmallVector<CaptureRecord> captureRecords;
  bool requiresDynamicScanFeature = false;
  bool requiresEventSnapshotFeature = false;
  bool requiresContainerBitstreamFeature = false;
  bool requiresRecursiveBitstreamFeature = false;
};

} // namespace talos::bytecode

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODEENCODER_H
