#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/DialectImplementation.h"
#include "mlir/Interfaces/FunctionInterfaces.h"
#include "mlir/Transforms/InliningUtils.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

#include "talos/Dialect/Schedule/ScheduleDialect.cpp.inc"
#include "talos/Dialect/Schedule/ScheduleEnums.cpp.inc"
namespace talos::schedule {
static FailureOr<SmallVector<uint64_t>> parseCoveragePoints(AsmParser &parser) {
  SmallVector<uint64_t> points;
  if (failed(parser.parseCommaSeparatedList(AsmParser::Delimiter::Square, [&] {
        uint64_t point;
        if (failed(parser.parseInteger(point)))
          return failure();
        points.push_back(point);
        return success();
      })))
    return failure();
  return points;
}
} // namespace talos::schedule
#define GET_ATTRDEF_CLASSES
#include "talos/Dialect/Schedule/ScheduleAttrs.cpp.inc"
namespace talos::schedule {
namespace {
struct ReadyInlinerInterface final : DialectInlinerInterface {
  using DialectInlinerInterface::DialectInlinerInterface;
  bool isLegalToInline(Operation *op, Region *, bool, IRMapping &) const final {
    // Cloning preserves ordered accesses to the same pending set. Regions
    // are formed after body inlining; other schedule actions retain their
    // existing callable/activation restrictions.
    // State-plane, NBA accumulator, NBA index, ready-set word and mask word
    // accesses are plain memory accesses; an NBA stage, a handle-addressed
    // access and a handle-addressed transition inline like the runtime calls
    // they stand for.
    return isa<NativeReadyReadOp, NativeReadyUpdateOp, NativeReadyCommitOp,
               NativeReadyMergeOp, NativeReadyWordLoadOp,
               NativeReadyWordStoreOp, NativeMaskLoadOp, NativeMaskStoreOp,
               NativeStateAddressOp, NativeStateWindowAddressOp,
               NativeStateLoadOp, NativeStateStoreOp,
               NativeNBAAccumulatorAddressOp, NativeNBAAccumulatorLoadOp,
               NativeNBAAccumulatorStoreOp, NativeNBAIndexLoadOp,
               NativeNBAIndexStoreOp, NativeNBAStageOp, NativeStateLoadHandleOp,
               NativeStateLoadHandleBytesOp, NativeStateStoreHandleOp,
               NativeStateStoreHandleBytesOp, NativeStateFrameStoreOp,
               NativeStateLoadAutomaticOp, NativeHandleTransitionOp,
               NativeHandleTransitionBytesOp>(op);
  }
};
} // namespace
Operation *ScheduleDialect::materializeConstant(OpBuilder &builder,
                                               Attribute value, Type type,
                                               Location loc) {
  // A canonical plane's address is a constant; a contribution plane's is not.
  auto plane = dyn_cast<StatePlaneAttr>(value);
  if (plane && isCanonicalStatePlane(plane.getValue()) &&
      type == LLVM::LLVMPointerType::get(builder.getContext()))
    return NativeStateAddressOp::create(builder, loc, plane.getValue());
  // A handle guard folds to the invalid handle, an i64 constant.
  auto integer = dyn_cast<IntegerAttr>(value);
  if (integer && type.isSignlessInteger(64) && integer.getType() == type)
    return arith::ConstantOp::create(builder, loc, type, integer);
  return nullptr;
}

// The typed fields that replaced name tests and untyped markers have their
// payload and belong on one kind of operation: a function's roles, a fixed
// NBA slot global's field, a module's VPI write profile. Passes read them
// through typed accessors, which would take a misplaced or mistyped field for
// an absent one. Other fields are not checked here.
LogicalResult
ScheduleDialect::verifyOperationAttribute(Operation *operation,
                                          NamedAttribute attribute) {
  std::optional<Field> field = symbolizeField(attribute.getName().strref());
  if (!field)
    return success();
  Attribute value = attribute.getValue();
  auto error = [&] {
    return operation->emitOpError("attribute '")
           << attribute.getName().strref() << "' ";
  };
  switch (*field) {
  case Field::EvalNbaChunkBoundary:
    if (!isa<LLVM::LoadOp>(operation) ||
        !operation->getResult(0).getType().isInteger(32) ||
        !operation->getBlock() ||
        operation->getBlock()->getNumArguments() != 1 ||
        !operation->getBlock()->getArgument(0).getType().isInteger(32))
      return error() << "requires an i32 size load and an i32 queue cursor";
    [[fallthrough]];
  case Field::EvalNbaRecordBoundary:
    if (!isa<UnitAttr>(value))
      return error() << "has the wrong payload kind";
    if (!isa<LLVM::LoadOp>(operation))
      return error() << "belongs on a load an NBA barrier reaches before a "
                        "record";
    return success();
  case Field::EvalInlineWordImport:
    if (!isa<UnitAttr>(value))
      return error() << "has the wrong payload kind";
    if (!isa<sim::SimDPICallOp, LLVM::CallOp>(operation))
      return error() << "belongs on a DPI import or its lowered call";
    return success();
  case Field::EvalHandoffContinuation:
    if (!isa<FlatSymbolRefAttr>(value))
      return error() << "requires a body symbol";
    if (!isa<sim::SimReturnOp>(operation))
      return error() << "belongs on a simulation return";
    return success();
  case Field::EvalHandoffBody:
    if (!isa<FlatSymbolRefAttr>(value))
      return error() << "requires a body symbol";
    if (!isa<sim::SimSuspendDelayOp, NativeSuspendDelayOp>(operation))
      return error() << "belongs on a delay suspension";
    return success();
  case Field::EvalHandoffEnd:
    if (!isa<FlatSymbolRefAttr>(value))
      return error() << "requires a body symbol";
    if (!isa<sim::SimReturnOp>(operation))
      return error() << "belongs on a simulation return";
    return success();
  case Field::EvalHandoffBodies: {
    auto bodies = dyn_cast<ArrayAttr>(value);
    if (!bodies || bodies.empty() ||
        !llvm::all_of(bodies, [](Attribute body) {
          return isa<FlatSymbolRefAttr>(body);
        }))
      return error() << "requires a nonempty array of body symbols";
    if (!isa<sim::SimFuncOp>(operation))
      return error() << "belongs on a simulation function";
    return success();
  }
  case Field::EvalRearmContinuation: {
    auto site = dyn_cast<IntegerAttr>(value);
    if (!site || !site.getType().isSignlessInteger(32) ||
        site.getValue().isZero())
      return error() << "requires a nonzero i32 continuation";
    if (!isa<sim::SimReturnOp>(operation))
      return error() << "belongs on a simulation return";
    return success();
  }
  case Field::EvalNBAResetRoots: {
    if (!isa<sim::SimDesignOp>(operation))
      return error() << "belongs on a simulation design";
    auto entries = dyn_cast<DenseI64ArrayAttr>(value);
    if (!entries || entries.size() % 3)
      return error() << "requires root, binary level and weight triples";
    llvm::SmallDenseSet<int64_t> roots;
    auto data = entries.asArrayRef();
    for (size_t i = 0; i < data.size(); i += 3)
      if (data[i] < 0 || !roots.insert(data[i]).second ||
          (data[i + 1] != 0 && data[i + 1] != 1) || data[i + 2] < 2 ||
          data[i + 2] > 1024)
        return error() << "requires unique roots, binary levels and weights in "
                          "[2, 1024]";
    return success();
  }
  case Field::EvalRole:
    if (!isa<EvalRoleAttr>(value))
      return error() << "has the wrong payload kind";
    if (!isa<FunctionOpInterface>(operation))
      return error() << "belongs on a function";
    return success();
  case Field::NbaSlot:
    if (!isa<NBASlotAttr>(value))
      return error() << "has the wrong payload kind";
    if (!isa<LLVM::GlobalOp>(operation))
      return error() << "belongs on an llvm.mlir.global";
    return success();
  case Field::EvalWritableVpi:
    if (!isa<UnitAttr>(value))
      return error() << "has the wrong payload kind";
    if (!isa<ModuleOp>(operation))
      return error() << "belongs on a module";
    return success();
  case Field::FusedObservedResume: {
    if (!isa<UnitAttr>(value))
      return error() << "has the wrong payload kind";
    if (!isa<sim::SimSuspendEdgeOp, NativeSuspendEdgeOp>(operation))
      return error() << "belongs on an edge suspension";
    // The resumed blocks are those this wait reaches. A callable runs in its
    // caller's activation, so only the one wait of a spawned process names
    // them.
    auto function = dyn_cast<sim::SimFuncOp>(operation->getParentOp());
    unsigned suspensions = 0;
    if (function)
      function.walk([&](Operation *nested) {
        suspensions += sim::isSuspensionOp(nested);
      });
    if (!function || suspensions != 1 ||
        llvm::is_contained({sim::EntryKind::Function, sim::EntryKind::Task,
                            sim::EntryKind::Observer},
                           function.getEntryKind()))
      return error() << "belongs on the only suspension of a process";
    return success();
  }
  default:
    return success();
  }
}

void ScheduleDialect::initialize() {
  addInterfaces<ReadyInlinerInterface>();
  addOperations<
#define GET_OP_LIST
#include "talos/Dialect/Schedule/ScheduleOps.cpp.inc"
      >();
  addAttributes<
#define GET_ATTRDEF_LIST
#include "talos/Dialect/Schedule/ScheduleAttrs.cpp.inc"
      >();
}
} // namespace talos::schedule
