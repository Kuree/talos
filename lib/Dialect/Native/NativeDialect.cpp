//===- NativeDialect.cpp - Native backend metadata ------------------------===//

#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Native/EmbeddedDesignValidator.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/DialectImplementation.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;
using namespace talos::native;

#include "talos/Dialect/Native/NativeDialect.cpp.inc"

MLIR_DEFINE_EXPLICIT_TYPE_ID(talos::native::EmbeddedDesignValidator)

#define GET_ATTRDEF_CLASSES
#include "talos/Dialect/Native/NativeAttrs.cpp.inc"

Attribute RuntimeEntryAttr::parse(AsmParser &parser, Type) {
  StringRef keyword;
  SMLoc location = parser.getCurrentLocation();
  if (parser.parseLess() || parser.parseKeyword(&keyword) ||
      parser.parseGreater())
    return {};
  std::optional<talos::NativeRuntimeEntry> entry =
      talos::getNativeRuntimeEntry(("talos_rt_v1_" + keyword).str());
  if (!entry)
    entry = talos::getNativeRuntimeEntry(("talos_rt_" + keyword).str());
  if (!entry) {
    parser.emitError(location, "unknown native runtime entry '")
        << keyword << "'";
    return {};
  }
  return get(parser.getContext(), *entry);
}

void RuntimeEntryAttr::print(AsmPrinter &printer) const {
  StringRef symbol = talos::getNativeRuntimeSymbol(getEntry());
  if (!symbol.consume_front("talos_rt_v1_"))
    symbol.consume_front("talos_rt_");
  printer << '<' << symbol << '>';
}

void NativeDialect::initialize() {
  addAttributes<
#define GET_ATTRDEF_LIST
#include "talos/Dialect/Native/NativeAttrs.cpp.inc"
      >();
}

template <typename... Elements> static bool allOf(ArrayAttr array) {
  return llvm::all_of(array, llvm::IsaPred<Elements...>);
}

LogicalResult
NativeDialect::verifyOperationAttribute(Operation *operation,
                                        NamedAttribute attribute) {
  if (failed(discardable::verify<
             OptimizationLevel, MaxStateDomainFunctions,
             DisableTwoStateSpecialization, TwoState, SampledPlacement,
             DebugTiming, FallbackReport, ExplainScheduler, CheckWakeups,
             ProcessesMaterialized, ClosedExecutable, StartupStateSync,
             StartupResolveInitialDrivers, StartupVpi, ReadableEvalState,
             NoVPIApplication, RuntimeEntry, Partition, PartitionManifest,
             PartitionManifests, ElementDefaults, ElementReals,
             PhysicalPartitionManifest, Frame, FrameInputs, FrameCheckpoint,
             EntryKind, ScratchSize, ObserverWidth, ObserverFourState,
             SpawnCaptureOffsets, SpawnCaptureSize, VirtualOwner,
             InitializationScope, MethodArgumentSizes, MethodArgumentRoots,
             MethodVtablePath, SynchronousTaskBody, SynchronousTaskCall,
             TableWait, Unmanaged, SharedCallback, RuntimePublicationCertified,
             RankedSignalWriter, OwnerReleaseInstrumented, BytecodeOwnerRelease,
             DriverId, DriverLow, NetId, ExactDriverRange, WholeDriver,
             MirrorContribution, GuardedBulkDrive, CleanBulkDrive,
             BulkCopySourceAssumeClean, GuardedRefStore, StateBasesPerIteration,
             PrivateClassField, PrivateQueue, ManagedRootActivationPrologue,
             TransferredReferences, NoTransitionRoots, UnreportedStoreRoots,
             StringGlobal, SdfTableGlobal, SdfTableBytes, ScanPrefixGlobal,
             FileScanPrefixGlobal, AggregateBitstreamPlanGlobal,
             AggregateMemberTable, ContainerPatternPlanGlobal,
             ContainerPatternPlanSize, BoxTypeId, VpiCallId, VpiLocalId>(
          operation, attribute)))
    return failure();
  StringRef name = attribute.getName().strref();
  Attribute value = attribute.getValue();
  auto error = [&]() {
    return operation->emitOpError("attribute '") << name << "' ";
  };
  bool moduleOption = name == SampledPlacement::getNameStr() ||
                      name == OptimizationLevel::getNameStr() ||
                      name == MaxStateDomainFunctions::getNameStr() ||
                      name == DisableTwoStateSpecialization::getNameStr() ||
                      name == TwoState::getNameStr() ||
                      name == DebugTiming::getNameStr() ||
                      name == FallbackReport::getNameStr() ||
                      name == ExplainScheduler::getNameStr() ||
                      name == CheckWakeups::getNameStr() ||
                      name == ProcessesMaterialized::getNameStr() ||
                      name == ClosedExecutable::getNameStr() ||
                      name == StartupStateSync::getNameStr() ||
                      name == StartupResolveInitialDrivers::getNameStr() ||
                      name == StartupVpi::getNameStr() ||
                      name == ReadableEvalState::getNameStr() ||
                      name == NoVPIApplication::getNameStr() ||
                      name == PartitionManifests::getNameStr() ||
                      name == ElementDefaults::getNameStr() ||
                      name == ElementReals::getNameStr() ||
                      name == PhysicalPartitionManifest::getNameStr() ||
                      name == FrameCheckpoint::getNameStr();
  if (moduleOption && !isa<ModuleOp>(operation))
    return error() << "belongs on a module";
  if (name == StateBasesPerIteration::getNameStr() &&
      !isa<LLVM::SwitchOp>(operation))
    return error() << "belongs on an llvm.switch";
  if (name == RuntimeEntry::getNameStr()) {
    talos::NativeRuntimeEntry entry = cast<RuntimeEntryAttr>(value).getEntry();
    auto function = dyn_cast<LLVM::LLVMFuncOp>(operation);
    if (!function || !function.isExternal())
      return error() << "belongs on an external llvm.func";
    StringRef symbol = talos::getNativeRuntimeSymbol(entry);
    if (function.getSymName() != symbol)
      return error() << "names @" << symbol << " but the function is @"
                     << function.getSymName();
    // The runtime library defines its entries as C functions.
    if (function.getCConv() != LLVM::cconv::CConv::C)
      return error() << "declares @" << symbol << " with the "
                     << LLVM::cconv::stringifyCConv(function.getCConv())
                     << " calling convention; runtime entries use the C "
                        "calling convention";
    LLVM::LLVMFunctionType prototype =
        talos::getNativeRuntimeFunctionType(operation->getContext(), entry);
    if (function.getFunctionType() != prototype)
      return error() << "declares @" << symbol << " with an incompatible type "
                     << function.getFunctionType() << "; its prototype is "
                     << prototype;
  }
  if ((name == PartitionManifest::getNameStr() ||
       name == PhysicalPartitionManifest::getNameStr()) &&
      !allOf<PartitionAttr>(cast<ArrayAttr>(value)))
    return error() << "must contain only #native.partition entries";
  if (name == PartitionManifests::getNameStr() &&
      !allOf<DesignPartitionsAttr>(cast<ArrayAttr>(value)))
    return error() << "must contain only #native.design_partitions entries";
  if (name == ElementDefaults::getNameStr() &&
      !allOf<ElementDefaultAttr>(cast<ArrayAttr>(value)))
    return error() << "must contain only #native.element_default entries";
  if (name == ElementReals::getNameStr() &&
      !allOf<ElementRealsAttr>(cast<ArrayAttr>(value)))
    return error() << "must contain only #native.element_reals entries";
  return success();
}

LogicalResult
ElementRealsAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                         uint64_t typeId, DenseI64ArrayAttr spans) {
  if (typeId == 0)
    return emitError() << "element reals require a nonzero type ID";
  if (!spans || spans.empty() || spans.size() % 5 != 0)
    return emitError() << "element reals require five numbers per span";
  return success();
}

LogicalResult
ElementDefaultAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                           uint64_t typeId, DenseI8ArrayAttr image,
                           DenseI64ArrayAttr events,
                           DenseI64ArrayAttr strings) {
  if (typeId == 0)
    return emitError() << "element default requires a nonzero type ID";
  if (!image || image.empty())
    return emitError() << "element default requires a nonempty image";
  if (events && (events.empty() || events[0] < 0 ||
                 !llvm::is_sorted(events.asArrayRef(), std::less_equal<>())))
    return emitError() << "element default events must be ascending offsets";
  if (strings && strings.empty())
    return emitError() << "element default strings must not be empty";
  return success();
}

LogicalResult
PartitionAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                      StringAttr id, ArrayAttr owners, ArrayAttr members,
                      ArrayAttr imports, ArrayAttr exports,
                      ArrayAttr dependencies) {
  if (!id || id.empty())
    return emitError() << "native partition requires an ID";
  if (owners && !allOf<StringAttr>(owners))
    return emitError() << "native partition owners must be strings";
  if (!allOf<FlatSymbolRefAttr>(members) ||
      !allOf<FlatSymbolRefAttr>(imports) || !allOf<FlatSymbolRefAttr>(exports))
    return emitError()
           << "native partition members, imports and exports must be symbols";
  if (!allOf<StringAttr>(dependencies))
    return emitError() << "native partition dependencies must be partition IDs";
  return success();
}

LogicalResult
DesignPartitionsAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                             StringAttr design, ArrayAttr partitions) {
  if (!allOf<PartitionAttr>(partitions))
    return emitError()
           << "design partitions must contain only #native.partition entries";
  return success();
}

LogicalResult FrameAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                                uint64_t size, uint64_t alignment,
                                uint64_t checksum,
                                DenseI32ArrayAttr continuations,
                                ArrayAttr fields) {
  if (alignment == 0 || (alignment & (alignment - 1)) != 0)
    return emitError() << "native frame alignment must be a power of two";
  if (!allOf<FrameFieldAttr>(fields))
    return emitError() << "native frame fields must be #native.frame_field";
  return success();
}

LogicalResult
FrameSiteAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                      DenseI64ArrayAttr identity, ArrayAttr types) {
  if (identity.size() != 4)
    return emitError() << "native frame site identity has four words";
  if (!allOf<TypeAttr>(types))
    return emitError() << "native frame site types must be type attributes";
  return success();
}

LogicalResult
FrameInputsAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                        FunctionType signature, DenseI64ArrayAttr identity,
                        DenseI64ArrayAttr abi, ArrayAttr continuations,
                        ArrayAttr captures) {
  if (identity.size() != 3 || abi.size() != 4)
    return emitError()
           << "native frame inputs have three identity and four ABI words";
  if (!allOf<FrameSiteAttr>(continuations))
    return emitError()
           << "native frame continuations must be #native.frame_site";
  return success();
}

LogicalResult
FrameCheckpointAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                            Attribute layout, ArrayAttr functions) {
  if (!allOf<SymbolRefAttr>(functions))
    return emitError() << "native frame checkpoint lists function symbols";
  return success();
}
