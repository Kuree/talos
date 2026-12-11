//===- SimulationDPIThunkLowering.cpp - Native DPI C thunks ------------===//

#include "SimulationDPILowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/PatternMatch.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/Twine.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>

using namespace mlir;

namespace talos::detail {

namespace {

Type dpiScalarType(MLIRContext *context, uint32_t category) {
  switch (category) {
  case 0:
  case 1:
  case 2:
    return IntegerType::get(context, 8);
  case 3:
    return IntegerType::get(context, 16);
  case 4:
    return IntegerType::get(context, 32);
  case 5:
    return IntegerType::get(context, 64);
  case 10:
    return Float32Type::get(context);
  case 11:
    return Float64Type::get(context);
  default:
    return {};
  }
}

bool isDPIVector(uint32_t category) { return category == 6 || category == 7; }

bool isDPIString(uint32_t category) {
  return category == static_cast<uint32_t>(dpi::ABIKind::String);
}

bool isDPIChandle(uint32_t category) {
  return category == static_cast<uint32_t>(dpi::ABIKind::Chandle);
}

bool isDPIReal(uint32_t category) {
  return category == static_cast<uint32_t>(dpi::ABIKind::ShortReal) ||
         category == static_cast<uint32_t>(dpi::ABIKind::Real);
}

bool isDPIOpenArray(uint32_t category) {
  return category == static_cast<uint32_t>(dpi::ABIKind::OpenArray);
}

bool isDPIAggregate(uint32_t category) {
  return category == static_cast<uint32_t>(dpi::ABIKind::UnpackedAggregate);
}

uint8_t dpiDescriptorKind(const DPIOperandABI &abi) {
  if (isDPIString(abi.category))
    return TALOS_RT_DBREG_STRING;
  if (isDPIOpenArray(abi.category))
    return TALOS_RT_DBREG_OPEN_ARRAY;
  if (isDPIAggregate(abi.category))
    return TALOS_RT_DBREG_AGGREGATE;
  if (abi.category == static_cast<uint32_t>(dpi::ABIKind::ShortReal))
    return TALOS_RT_DBREG_REAL32;
  if (abi.category == static_cast<uint32_t>(dpi::ABIKind::Real))
    return TALOS_RT_DBREG_REAL64;
  return abi.fourState ? TALOS_RT_DBREG_LOGIC : TALOS_RT_DBREG_BITS;
}

struct DPIWriteback {
  DPIOperandABI abi;
  Value buffer;
  uint64_t outputIndex = 0;
};

struct DPIThunkSpec {
  Operation *operation;
  Location location;
  uint32_t importID;
  StringAttr cIdentifier;
  ArrayAttr abiSignature;
  uint64_t logicalInputs;
  bool isTask;
};

LogicalResult materializeDPIThunk(ModuleOp module, const DPIThunkSpec &spec,
                                  DenseSet<uint32_t> &generated) {
  MLIRContext *context = module.getContext();
  Location location = spec.location;
  OpBuilder builder(context);
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i8 = builder.getI8Type();
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  Type voidType = LLVM::LLVMVoidType::get(context);
  uint64_t logicalInputs = spec.logicalInputs;
  if (logicalInputs > spec.abiSignature.size())
    return spec.operation->emitError("has invalid DPI thunk operand metadata");
  StringRef cIdentifier = spec.cIdentifier.getValue();
  if (cIdentifier == "main" || isNativeRuntimeSymbol(cIdentifier) ||
      cIdentifier.starts_with("__talos_"))
    return spec.operation->emitError()
           << "DPI C identifier '" << cIdentifier
           << "' collides with a reserved generated/runtime symbol";
  uint64_t logicalOutputs = spec.abiSignature.size() - logicalInputs;
  SmallVector<DPIOperandABI> abi;
  for (Attribute attribute : spec.abiSignature) {
    FailureOr<DPIOperandABI> parsed =
        parseDPIOperandABI(attribute, spec.operation);
    if (failed(parsed))
      return failure();
    abi.push_back(*parsed);
  }

  auto callbackType = LLVM::LLVMFunctionType::get(
      i32, {pointer, i32, pointer, i32, pointer, i32, pointer}, false);
  std::string thunkName = ("__talos_dpi_thunk_" + Twine(spec.importID)).str();
  if (Operation *symbol = module.lookupSymbol(thunkName)) {
    auto existing = dyn_cast<LLVM::LLVMFuncOp>(symbol);
    if (!existing || existing.getFunctionType() != callbackType ||
        existing.getCConv() != LLVM::CConv::C)
      return spec.operation->emitError(
          "existing DPI thunk has an incompatible C callback type");
    auto cIdentifier = dpi::get<dpi::CIdentifier>(existing);
    auto signature = dpi::get<dpi::ABISignature>(existing);
    auto compatible = [](ArrayAttr lhs, ArrayAttr rhs) {
      if (!lhs || !rhs || lhs.size() != rhs.size())
        return false;
      for (auto [left, right] : llvm::zip_equal(lhs, rhs)) {
        auto leftABI = dyn_cast<dpi::ABIAttr>(left);
        auto rightABI = dyn_cast<dpi::ABIAttr>(right);
        if (!leftABI || !rightABI || leftABI.getKind() != rightABI.getKind() ||
            leftABI.getDirection() != rightABI.getDirection())
          return false;
        if (leftABI.getKind() != dpi::ABIKind::OpenArray && leftABI != rightABI)
          return false;
      }
      return true;
    };
    if (!cIdentifier || cIdentifier != spec.cIdentifier ||
        !compatible(signature, spec.abiSignature))
      return spec.operation->emitError()
             << "conflicts with another DPI import using ID " << spec.importID;
    return success();
  }

  builder.setInsertionPointToStart(module.getBody());
  auto thunk =
      LLVM::LLVMFuncOp::create(builder, location, thunkName, callbackType);
  generated.insert(spec.importID);
  thunk.setLinkage(LLVM::Linkage::Internal);
  dpi::set<dpi::ImportId>(thunk, builder.getI32IntegerAttr(spec.importID));
  dpi::set<dpi::CIdentifier>(thunk, spec.cIdentifier);
  dpi::set<dpi::ABISignature>(thunk, spec.abiSignature);
  bool openSignature = llvm::any_of(spec.abiSignature, [](Attribute attribute) {
    auto abi = dyn_cast<dpi::ABIAttr>(attribute);
    return abi && abi.getKind() == dpi::ABIKind::OpenArray;
  });
  dpi::set<dpi::ABIHash>(
      thunk, builder.getI64IntegerAttr(
                 openSignature ? 0
                               : dpi::getSignatureHash(spec.abiSignature,
                                                       logicalInputs)));
  Block *entry = thunk.addEntryBlock(builder);
  Block *validate = new Block;
  Block *invoke = new Block;
  Block *invalid = new Block;
  thunk.getBody().push_back(validate);
  thunk.getBody().push_back(invoke);
  thunk.getBody().push_back(invalid);
  builder.setInsertionPointToStart(entry);
  Value inputsMatch = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, entry->getArgument(3),
      llvmConstant(builder, location, i32, logicalInputs));
  Value outputsMatch = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, entry->getArgument(5),
      llvmConstant(builder, location, i32, logicalOutputs));
  Value countsMatch =
      arith::AndIOp::create(builder, location, inputsMatch, outputsMatch);
  LLVM::CondBrOp::create(builder, location, countsMatch, validate, invalid);
  builder.setInsertionPointToStart(invalid);
  LLVM::ReturnOp::create(
      builder, location,
      llvmConstant(builder, location, i32, TALOS_RT_INVALID_ARGUMENT));

  builder.setInsertionPointToStart(validate);
  Value null = LLVM::ZeroOp::create(builder, location, pointer);
  Value inputs = entry->getArgument(2);
  Value outputs = entry->getArgument(4);
  Type descriptorType = LLVM::LLVMStructType::getLiteral(
      context, {i8, i8, builder.getI16Type(), i32, pointer, pointer, i64});
  auto descriptorPointer = [&](Value base, uint64_t index, uint32_t field) {
    Value descriptor =
        elementGEP(builder, location, base, descriptorType, index);
    return fieldGEP(builder, location, descriptor, descriptorType, field);
  };
  Value descriptorsMatch =
      llvmConstant(builder, location, builder.getI1Type(), 1);
  auto requireEqual = [&](Value actual, Value expected) {
    Value equal = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, actual, expected);
    descriptorsMatch =
        arith::AndIOp::create(builder, location, descriptorsMatch, equal);
  };
  auto validateDescriptor = [&](Value base, uint64_t index,
                                const DPIOperandABI &entryABI) {
    uint32_t descriptorWidth =
        (isDPIOpenArray(entryABI.category) || isDPIAggregate(entryABI.category))
            ? 64
            : entryABI.width;
    requireEqual(
        LLVM::LoadOp::create(builder, location, i8,
                             descriptorPointer(base, index, 0), 1),
        llvmConstant(builder, location, i8, dpiDescriptorKind(entryABI)));
    requireEqual(LLVM::LoadOp::create(builder, location, i8,
                                      descriptorPointer(base, index, 1), 1),
                 llvmConstant(builder, location, i8,
                              entryABI.isSigned ? TALOS_RT_DBREG_SIGNED : 0));
    requireEqual(LLVM::LoadOp::create(builder, location, builder.getI16Type(),
                                      descriptorPointer(base, index, 2), 2),
                 llvmConstant(builder, location, builder.getI16Type(), 0));
    requireEqual(LLVM::LoadOp::create(builder, location, i32,
                                      descriptorPointer(base, index, 3), 4),
                 llvmConstant(builder, location, i32, descriptorWidth));
    requireEqual(LLVM::LoadOp::create(builder, location, i64,
                                      descriptorPointer(base, index, 6), 8),
                 llvmConstant(builder, location, i64,
                              (uint64_t{descriptorWidth} + 63) / 64));
  };
  for (uint64_t index = 0; index != logicalInputs; ++index)
    validateDescriptor(inputs, index, abi[index]);
  for (uint64_t index = 0; index != logicalOutputs; ++index)
    validateDescriptor(outputs, index, abi[logicalInputs + index]);
  LLVM::CondBrOp::create(builder, location, descriptorsMatch, invoke, invalid);

  builder.setInsertionPointToStart(invoke);
  auto planePointer = [&](Value base, uint64_t index, bool unknown) -> Value {
    return LLVM::LoadOp::create(
        builder, location, pointer,
        descriptorPointer(base, index, unknown ? 5 : 4));
  };
  auto readWord = [&](Value plane, uint64_t word) -> Value {
    return LLVM::LoadOp::create(builder, location, i32,
                                byteGEP(builder, location, plane, word * 4), 4);
  };
  auto writeWord = [&](Value plane, uint64_t word, Value value) {
    LLVM::StoreOp::create(builder, location, value,
                          byteGEP(builder, location, plane, word * 4), 4);
  };
  auto readScalar = [&](uint64_t inputIndex,
                        const DPIOperandABI &entryABI) -> Value {
    Type scalar = dpiScalarType(context, entryABI.category);
    if (isDPIReal(entryABI.category))
      return LLVM::LoadOp::create(builder, location, scalar,
                                  planePointer(inputs, inputIndex, false),
                                  entryABI.width / 8);
    Value value64 = LLVM::LoadOp::create(
        builder, location, i64, planePointer(inputs, inputIndex, false), 8);
    Value value = castIntegerWidth(builder, location, value64, scalar);
    if (entryABI.category != 1 || !entryABI.fourState)
      return value;
    Value unknown64 = LLVM::LoadOp::create(
        builder, location, i64, planePointer(inputs, inputIndex, true), 8);
    Value unknown = castIntegerWidth(builder, location, unknown64, i8);
    Value one = llvmConstant(builder, location, i8, 1);
    Value aval = arith::XOrIOp::create(builder, location, value, unknown);
    Value b = arith::AndIOp::create(builder, location, unknown, one);
    Value shifted = arith::ShLIOp::create(builder, location, b, one);
    return arith::OrIOp::create(
        builder, location, shifted,
        arith::AndIOp::create(builder, location, aval, one));
  };
  auto readOpaqueWord = [&](uint64_t inputIndex) -> Value {
    return LLVM::LoadOp::create(builder, location, i64,
                                planePointer(inputs, inputIndex, false), 8);
  };
  auto readString = [&](uint64_t inputIndex) -> Value {
    Value scratch = entryAlloca(builder, location, i8, 8, 1);
    Value bytes = entryAlloca(builder, location, pointer, 1, 8);
    Value size = entryAlloca(builder, location, i64, 1, 8);
    LLVM::CallOp::create(
        builder, location, TypeRange{i32},
        getNativeRuntimeCallee(context, NativeRuntimeEntry::StringView),
        ValueRange{readOpaqueWord(inputIndex), scratch, bytes, size});
    return LLVM::LoadOp::create(builder, location, pointer, bytes, 8);
  };
  auto readChandle = [&](uint64_t inputIndex) -> Value {
    return LLVM::IntToPtrOp::create(builder, location, pointer,
                                    readOpaqueWord(inputIndex));
  };
  auto makeScalarBuffer = [&](uint64_t inputIndex,
                              const DPIOperandABI &entryABI,
                              bool initialize) -> Value {
    Type scalar = dpiScalarType(context, entryABI.category);
    Value value = initialize ? readScalar(inputIndex, entryABI)
                             : LLVM::ZeroOp::create(builder, location, scalar);
    return makeDPIPlaneStorage(
        builder, location, value,
        std::min<unsigned>(8, scalar.getIntOrFloatBitWidth() / 8));
  };
  auto makeVectorBuffer = [&](uint64_t inputIndex,
                              const DPIOperandABI &entryABI,
                              bool initialize) -> Value {
    uint64_t words = (uint64_t{entryABI.width} + 31) / 32;
    Type element =
        entryABI.category == 7
            ? Type(LLVM::LLVMStructType::getLiteral(context, {i32, i32}))
            : Type(i32);
    Value buffer = entryAlloca(builder, location, element, words, 4);
    Value valuePlane =
        initialize ? planePointer(inputs, inputIndex, false) : null;
    Value unknownPlane = initialize && entryABI.fourState
                             ? planePointer(inputs, inputIndex, true)
                             : null;
    for (uint64_t word = 0; word != words; ++word) {
      Value value = initialize ? readWord(valuePlane, word)
                               : llvmConstant(builder, location, i32, 0);
      if (entryABI.category == 6) {
        LLVM::StoreOp::create(builder, location, value,
                              byteGEP(builder, location, buffer, word * 4), 4);
        continue;
      }
      Value unknown = initialize && entryABI.fourState
                          ? readWord(unknownPlane, word)
                          : llvmConstant(builder, location, i32, 0);
      Value aval = arith::XOrIOp::create(builder, location, value, unknown);
      LLVM::StoreOp::create(builder, location, aval,
                            byteGEP(builder, location, buffer, word * 8), 4);
      LLVM::StoreOp::create(builder, location, unknown,
                            byteGEP(builder, location, buffer, word * 8 + 4),
                            4);
    }
    return buffer;
  };
  auto makePointerBuffer = [&](uint64_t inputIndex,
                               const DPIOperandABI &entryABI,
                               bool initialize) -> Value {
    Value value = null;
    if (initialize)
      value = isDPIString(entryABI.category) ? readString(inputIndex)
                                             : readChandle(inputIndex);
    return makeDPIPlaneStorage(builder, location, value, 8);
  };

  SmallVector<Value> cArguments;
  SmallVector<DPIWriteback> writebacks;
  bool hasFunctionResult =
      !spec.isTask && logicalOutputs != 0 &&
      abi[logicalInputs].direction ==
          static_cast<uint32_t>(dpi::ArgumentDirection::Result);
  uint64_t outputCursor = hasFunctionResult ? 1 : 0;
  Value packedFunctionResult;
  if (hasFunctionResult) {
    const DPIOperandABI &resultABI = abi[logicalInputs];
    if (isDPIVector(resultABI.category)) {
      packedFunctionResult = makeVectorBuffer(0, resultABI, false);
      cArguments.push_back(packedFunctionResult);
      writebacks.push_back({resultABI, packedFunctionResult, 0});
    }
  }
  for (uint64_t index = 0; index != logicalInputs; ++index) {
    const DPIOperandABI &entryABI = abi[index];
    if (isDPIOpenArray(entryABI.category)) {
      cArguments.push_back(planePointer(inputs, index, false));
      if (entryABI.direction != 0) {
        if (outputCursor >= logicalOutputs)
          return spec.operation->emitError(
              "DPI thunk has too few open-array copy-out results");
        ++outputCursor;
      }
      continue;
    }
    if (isDPIAggregate(entryABI.category)) {
      cArguments.push_back(planePointer(inputs, index, false));
      if (entryABI.direction != 0) {
        if (outputCursor >= logicalOutputs)
          return spec.operation->emitError(
              "DPI thunk has too few aggregate copy-out results");
        ++outputCursor;
      }
      continue;
    }
    if (entryABI.direction == 0) {
      if (isDPIString(entryABI.category))
        cArguments.push_back(readString(index));
      else if (isDPIChandle(entryABI.category))
        cArguments.push_back(readChandle(index));
      else
        cArguments.push_back(isDPIVector(entryABI.category)
                                 ? makeVectorBuffer(index, entryABI, true)
                                 : readScalar(index, entryABI));
      continue;
    }
    if (entryABI.direction != 1 && entryABI.direction != 2)
      return spec.operation->emitError(
          "DPI thunk has an unsupported formal direction");
    bool initialize = entryABI.direction == 2;
    Value buffer =
        isDPIString(entryABI.category) || isDPIChandle(entryABI.category)
            ? makePointerBuffer(index, entryABI, initialize)
        : isDPIVector(entryABI.category)
            ? makeVectorBuffer(index, entryABI, initialize)
            : makeScalarBuffer(index, entryABI, initialize);
    cArguments.push_back(buffer);
    if (outputCursor >= logicalOutputs)
      return spec.operation->emitError(
          "DPI thunk has too few copy-out results");
    writebacks.push_back({entryABI, buffer, outputCursor++});
  }
  if (outputCursor != logicalOutputs)
    return spec.operation->emitError("DPI thunk has excess copy-out results");

  Type cResultType = voidType;
  if (spec.isTask)
    cResultType = i32;
  else if (hasFunctionResult && (isDPIString(abi[logicalInputs].category) ||
                                 isDPIChandle(abi[logicalInputs].category)))
    cResultType = pointer;
  else if (hasFunctionResult && !isDPIVector(abi[logicalInputs].category)) {
    cResultType = dpiScalarType(context, abi[logicalInputs].category);
    if (!cResultType)
      return spec.operation->emitError(
          "DPI function has an invalid result category");
  }
  SmallVector<Type> cArgumentTypes;
  llvm::transform(cArguments, std::back_inserter(cArgumentTypes),
                  [](Value value) { return value.getType(); });
  auto expectedCType =
      LLVM::LLVMFunctionType::get(cResultType, cArgumentTypes, false);
  LLVM::LLVMFuncOp cFunction =
      module.lookupSymbol<LLVM::LLVMFuncOp>(spec.cIdentifier.getValue());
  if (cFunction && cFunction.getFunctionType() != expectedCType)
    return spec.operation->emitError()
           << "DPI C identifier '" << spec.cIdentifier.getValue()
           << "' collides with an LLVM declaration of incompatible type";
  if (!cFunction)
    cFunction = getOrDeclareGeneratedFunction(
        module, spec.cIdentifier.getValue(), cResultType, cArgumentTypes);
  Value callbackStatus = llvmConstant(builder, location, i32, TALOS_RT_OK);
  auto mergeStatus = [&](Value next) {
    Value succeeded = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, callbackStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    callbackStatus = arith::SelectOp::create(builder, location, succeeded, next,
                                             callbackStatus);
  };

  // String copies allocate managed objects. Keep every completed copy-out in
  // one precise root range until all string results have been materialized.
  // This matters when a call has multiple output/inout strings: a later copy
  // may collect after an earlier copy has produced its managed word.
  SmallVector<Value> stringOutputSlots(logicalOutputs);
  uint64_t stringOutputCount = 0;
  for (uint64_t index = 0; index != logicalOutputs; ++index)
    if (isDPIString(abi[logicalInputs + index].category))
      ++stringOutputCount;
  Value stringRootRecord;
  Value stringRootLane;
  if (stringOutputCount != 0) {
    Value slots = entryAlloca(builder, location, i64, stringOutputCount, 8);
    uint64_t cursor = 0;
    for (uint64_t index = 0; index != logicalOutputs; ++index) {
      if (!isDPIString(abi[logicalInputs + index].category))
        continue;
      Value slot = byteGEP(builder, location, slots, cursor++ * 8);
      LLVM::StoreOp::create(builder, location,
                            llvmConstant(builder, location, i64, 0), slot, 8);
      stringOutputSlots[index] = slot;
    }
    Type rootType =
        LLVM::LLVMStructType::getLiteral(context, {pointer, i64, pointer, i64});
    stringRootRecord = entryAlloca(builder, location, rootType, 1, 8);
    LLVM::StoreOp::create(builder, location,
                          LLVM::ZeroOp::create(builder, location, rootType),
                          stringRootRecord, 8);
    stringRootLane =
        LLVM::CallOp::create(
            builder, location, TypeRange{pointer},
            getNativeRuntimeCallee(context, NativeRuntimeEntry::GcCurrentLane),
            entry->getArgument(0))
            .getResult();
    Value pushStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(context,
                                   NativeRuntimeEntry::GcManagedRootRangePush),
            ValueRange{stringRootLane, stringRootRecord, slots,
                       llvmConstant(builder, location, i64, stringOutputCount)})
            .getResult();
    mergeStatus(pushStatus);
  }
  SmallVector<Type> callResults;
  if (!isa<LLVM::LLVMVoidType>(cResultType))
    callResults.push_back(cResultType);
  auto call = LLVM::CallOp::create(builder, location, callResults,
                                   SymbolRefAttr::get(cFunction), cArguments);

  if (hasFunctionResult && !isDPIVector(abi[logicalInputs].category)) {
    Value result = call.getResult();
    const DPIOperandABI &resultABI = abi[logicalInputs];
    Value outputValue = planePointer(outputs, 0, false);
    if (isDPIString(resultABI.category)) {
      Value status =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(context,
                                     NativeRuntimeEntry::DpiStringCopy),
              ValueRange{entry->getArgument(0), result, stringOutputSlots[0]})
              .getResult();
      mergeStatus(status);
    } else if (isDPIChandle(resultABI.category)) {
      LLVM::StoreOp::create(
          builder, location,
          LLVM::PtrToIntOp::create(builder, location, i64, result), outputValue,
          8);
    } else if (resultABI.category == 1) {
      Value one = llvmConstant(builder, location, i8, 1);
      Value aval = arith::AndIOp::create(builder, location, result, one);
      Value shifted = arith::ShRUIOp::create(builder, location, result, one);
      Value bval = arith::AndIOp::create(builder, location, shifted, one);
      Value internal = arith::XOrIOp::create(builder, location, aval, bval);
      if (!resultABI.fourState)
        internal = arith::AndIOp::create(
            builder, location, aval,
            arith::XOrIOp::create(builder, location, bval, one));
      LLVM::StoreOp::create(builder, location,
                            castIntegerWidth(builder, location, internal, i64),
                            outputValue, 8);
      if (resultABI.fourState)
        LLVM::StoreOp::create(builder, location,
                              castIntegerWidth(builder, location, bval, i64),
                              planePointer(outputs, 0, true), 8);
    } else if (isDPIReal(resultABI.category)) {
      LLVM::StoreOp::create(builder, location, result, outputValue,
                            resultABI.width / 8);
    } else {
      LLVM::StoreOp::create(builder, location,
                            castIntegerWidth(builder, location, result, i64),
                            outputValue, 8);
    }
  }

  for (const DPIWriteback &writeback : writebacks) {
    Value outputValue = planePointer(outputs, writeback.outputIndex, false);
    if (isDPIString(writeback.abi.category)) {
      Value string =
          LLVM::LoadOp::create(builder, location, pointer, writeback.buffer, 8);
      Value status = LLVM::CallOp::create(
                         builder, location, TypeRange{i32},
                         getNativeRuntimeCallee(
                             context, NativeRuntimeEntry::DpiStringCopy),
                         ValueRange{entry->getArgument(0), string,
                                    stringOutputSlots[writeback.outputIndex]})
                         .getResult();
      mergeStatus(status);
      continue;
    }
    if (isDPIChandle(writeback.abi.category)) {
      Value value =
          LLVM::LoadOp::create(builder, location, pointer, writeback.buffer, 8);
      LLVM::StoreOp::create(
          builder, location,
          LLVM::PtrToIntOp::create(builder, location, i64, value), outputValue,
          8);
      continue;
    }
    if (!isDPIVector(writeback.abi.category)) {
      Type scalar = dpiScalarType(context, writeback.abi.category);
      Value value = LLVM::LoadOp::create(
          builder, location, scalar, writeback.buffer,
          std::min<unsigned>(8, scalar.getIntOrFloatBitWidth() / 8));
      if (writeback.abi.category == 1) {
        Value one = llvmConstant(builder, location, i8, 1);
        Value aval = arith::AndIOp::create(builder, location, value, one);
        Value shifted = arith::ShRUIOp::create(builder, location, value, one);
        Value bval = arith::AndIOp::create(builder, location, shifted, one);
        Value internal = arith::XOrIOp::create(builder, location, aval, bval);
        if (!writeback.abi.fourState)
          internal = arith::AndIOp::create(
              builder, location, aval,
              arith::XOrIOp::create(builder, location, bval, one));
        LLVM::StoreOp::create(
            builder, location,
            castIntegerWidth(builder, location, internal, i64), outputValue, 8);
        if (writeback.abi.fourState)
          LLVM::StoreOp::create(
              builder, location, castIntegerWidth(builder, location, bval, i64),
              planePointer(outputs, writeback.outputIndex, true), 8);
      } else if (isDPIReal(writeback.abi.category)) {
        LLVM::StoreOp::create(builder, location, value, outputValue,
                              writeback.abi.width / 8);
      } else {
        LLVM::StoreOp::create(builder, location,
                              castIntegerWidth(builder, location, value, i64),
                              outputValue, 8);
      }
      continue;
    }
    uint64_t words = (uint64_t{writeback.abi.width} + 31) / 32;
    Value outputUnknown =
        writeback.abi.fourState
            ? planePointer(outputs, writeback.outputIndex, true)
            : null;
    for (uint64_t word = 0; word != words; ++word) {
      if (writeback.abi.category == 6) {
        Value value = LLVM::LoadOp::create(
            builder, location, i32,
            byteGEP(builder, location, writeback.buffer, word * 4), 4);
        writeWord(outputValue, word, value);
        continue;
      }
      Value aval = LLVM::LoadOp::create(
          builder, location, i32,
          byteGEP(builder, location, writeback.buffer, word * 8), 4);
      Value bval = LLVM::LoadOp::create(
          builder, location, i32,
          byteGEP(builder, location, writeback.buffer, word * 8 + 4), 4);
      if (writeback.abi.fourState) {
        writeWord(outputValue, word,
                  arith::XOrIOp::create(builder, location, aval, bval));
        writeWord(outputUnknown, word, bval);
      } else {
        Value known = arith::XOrIOp::create(
            builder, location, bval, llvmConstant(builder, location, i32, -1));
        writeWord(outputValue, word,
                  arith::AndIOp::create(builder, location, aval, known));
      }
    }
  }

  if (spec.isTask) {
    Value zero = llvmConstant(builder, location, i32, 0);
    Value one = llvmConstant(builder, location, i32, 1);
    Value succeeded = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, call.getResult(), zero);
    Value disabled = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, call.getResult(), one);
    Value failureStatus = arith::SelectOp::create(
        builder, location, disabled,
        llvmConstant(builder, location, i32, TALOS_RT_DPI_DISABLE_UNSUPPORTED),
        llvmConstant(builder, location, i32, TALOS_RT_FATAL));
    Value taskStatus = arith::SelectOp::create(builder, location, succeeded,
                                               zero, failureStatus);
    mergeStatus(taskStatus);
  }
  if (stringOutputCount != 0) {
    for (uint64_t index = 0; index != logicalOutputs; ++index) {
      if (!stringOutputSlots[index])
        continue;
      Value value = LLVM::LoadOp::create(builder, location, i64,
                                         stringOutputSlots[index], 8);
      LLVM::StoreOp::create(builder, location, value,
                            planePointer(outputs, index, false), 8);
    }
    Value popStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(context,
                                   NativeRuntimeEntry::GcManagedRootRangePop),
            ValueRange{stringRootLane, stringRootRecord})
            .getResult();
    mergeStatus(popStatus);
  }
  LLVM::ReturnOp::create(builder, location, callbackStatus);
  if (llvm::any_of(abi, [](const DPIOperandABI &entry) {
        return isDPIString(entry.category);
      })) {
    declareNativeRuntime(module, NativeRuntimeEntry::StringView);
    declareNativeRuntime(module, NativeRuntimeEntry::DpiStringCopy);
    declareNativeRuntime(module, NativeRuntimeEntry::GcCurrentLane);
    declareNativeRuntime(module, NativeRuntimeEntry::GcManagedRootRangePush);
    declareNativeRuntime(module, NativeRuntimeEntry::GcManagedRootRangePop);
  }
  return success();
}

} // namespace

LogicalResult materializeDPIThunks(ModuleOp module) {
  DenseSet<uint32_t> generated;
  SmallVector<sim::SimCodeUnitDeclOp> declarations;
  sim::forEachDesignOp(module, [&](sim::SimCodeUnitDeclOp declaration) {
    if (dpi::has<dpi::Import>(declaration))
      declarations.push_back(declaration);
  });
  for (sim::SimCodeUnitDeclOp declaration : declarations) {
    auto importID = dpi::get<dpi::ImportId>(declaration);
    auto cIdentifier = dpi::get<dpi::CIdentifier>(declaration);
    auto signature = dpi::get<dpi::ABISignature>(declaration);
    auto logicalInputs = dpi::get<dpi::LogicalInputs>(declaration);
    if (!importID || !cIdentifier || !signature || !logicalInputs)
      return declaration.emitOpError(
          "has incomplete DPI import declaration metadata");
    DPIThunkSpec spec{
        declaration.getOperation(),
        declaration.getLoc(),
        static_cast<uint32_t>(importID.getValue().getZExtValue()),
        cIdentifier,
        signature,
        logicalInputs.getValue().getZExtValue(),
        dpi::has<dpi::Task>(declaration),
    };
    if (failed(materializeDPIThunk(module, spec, generated)))
      return failure();
  }

  SmallVector<sim::SimDPICallOp> sites;
  module.walk([&](sim::SimDPICallOp site) { sites.push_back(site); });
  for (sim::SimDPICallOp site : sites) {
    DPIThunkSpec spec{
        site.getOperation(),
        site.getLoc(),
        site.getImportId(),
        site.getCIdentifierAttr(),
        site.getAbiSignature(),
        site.getLogicalInputs().value_or(site.getArguments().size()),
        site.getIsTask(),
    };
    if (failed(materializeDPIThunk(module, spec, generated)))
      return failure();
  }
  if (failed(materializeDPIWordAdapters(module, sites, generated)))
    return failure();
  return materializeDPIExportWrappers(module);
}

} // namespace talos::detail
