//===- SimulationToLLVMCoroutineUtils.cpp - Shared lowering support -----===//

#include "NativeRuntimeCalls.h"
#include "NativeStateAccess.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Support/MathExtras.h"

#include <cassert>
#include <iterator>
#include <limits>

using namespace mlir;

namespace talos::detail {

namespace {
enum class PlanFieldKind : uint8_t { I32, I64, Pointer };
// The fields of talos_rt_native_schedule_plan, in order (runtime ABI.cpp
// asserts the runtime's layout). The dialect type and the byte size are both
// built from this one list.
constexpr PlanFieldKind nativeSchedulePlanFields[] = {
    PlanFieldKind::I32,     PlanFieldKind::I64,     PlanFieldKind::Pointer,
    PlanFieldKind::I64,     PlanFieldKind::I32,     PlanFieldKind::I32,
    PlanFieldKind::Pointer, PlanFieldKind::Pointer, PlanFieldKind::I64,
    PlanFieldKind::Pointer, PlanFieldKind::Pointer, PlanFieldKind::Pointer,
    PlanFieldKind::Pointer, PlanFieldKind::I32,     PlanFieldKind::I32,
    PlanFieldKind::Pointer, PlanFieldKind::I64,     PlanFieldKind::Pointer,
    PlanFieldKind::I64,     PlanFieldKind::Pointer, PlanFieldKind::I64,
    PlanFieldKind::Pointer, PlanFieldKind::Pointer, PlanFieldKind::Pointer,
    PlanFieldKind::I32,     PlanFieldKind::I32,     PlanFieldKind::Pointer,
    PlanFieldKind::I32,     PlanFieldKind::I32,     PlanFieldKind::Pointer,
    PlanFieldKind::I32,     PlanFieldKind::I32,     PlanFieldKind::Pointer,
    PlanFieldKind::I64,     PlanFieldKind::Pointer, PlanFieldKind::Pointer,
    PlanFieldKind::Pointer, PlanFieldKind::Pointer, PlanFieldKind::Pointer,
    PlanFieldKind::Pointer, PlanFieldKind::Pointer, PlanFieldKind::Pointer,
    PlanFieldKind::Pointer, PlanFieldKind::Pointer, PlanFieldKind::Pointer,
    PlanFieldKind::Pointer, PlanFieldKind::I64,     PlanFieldKind::Pointer,
    PlanFieldKind::I64,     PlanFieldKind::Pointer};
static_assert(std::size(nativeSchedulePlanFields) ==
              static_cast<size_t>(NativeSchedulePlanField::Count));

template <typename TypeT>
SmallVector<TypeT> nativeSchedulePlanFieldTypes(TypeT i32, TypeT i64,
                                                TypeT pointer) {
  SmallVector<TypeT> fields;
  for (PlanFieldKind kind : nativeSchedulePlanFields)
    fields.push_back(kind == PlanFieldKind::I32   ? i32
                     : kind == PlanFieldKind::I64 ? i64
                                                  : pointer);
  return fields;
}
} // namespace

LLVM::LLVMStructType getNativeSchedulePlanLLVMType(MLIRContext *context) {
  OpBuilder builder(context);
  return LLVM::LLVMStructType::getLiteral(
      context, nativeSchedulePlanFieldTypes<Type>(
                   builder.getI32Type(), builder.getI64Type(),
                   LLVM::LLVMPointerType::get(context)));
}

uint64_t getNativeSchedulePlanSize(const llvm::DataLayout &targetLayout) {
  llvm::LLVMContext context;
  // DataLayout caches struct layouts by type address. A layout local to this
  // context keeps a later context's type at a reused address from reading this
  // entry.
  llvm::DataLayout dataLayout(targetLayout.getStringRepresentation());
  auto *type =
      llvm::StructType::get(context, nativeSchedulePlanFieldTypes<llvm::Type *>(
                                         llvm::Type::getInt32Ty(context),
                                         llvm::Type::getInt64Ty(context),
                                         llvm::PointerType::get(context, 0)));
  return dataLayout.getTypeAllocSize(type).getFixedValue();
}

uint64_t getNativeOwnerRevocationSize(const llvm::DataLayout &targetLayout) {
  llvm::LLVMContext context;
  llvm::DataLayout dataLayout(targetLayout.getStringRepresentation());
  auto *i32 = llvm::Type::getInt32Ty(context);
  auto *i64 = llvm::Type::getInt64Ty(context);
  auto *pointer = llvm::PointerType::get(context, 0);
  auto *type =
      llvm::StructType::get(context, {i32, i32, pointer, i64, pointer, pointer,
                                      i32, i32, pointer, pointer});
  return dataLayout.getTypeAllocSize(type).getFixedValue();
}

Value getIncomingHandleOperand(BlockArgument argument,
                               SuccessorOperands operands,
                               const TypeConverter *converter) {
  unsigned index = argument.getArgNumber();
  unsigned produced = operands.getProducedOperandCount();
  if (index < produced)
    return {};
  OperandRange forwarded = operands.getForwardedOperands();
  ValueRange arguments =
      argument.getOwner()->getArguments().drop_front(produced);
  if (forwarded.getTypes() == arguments.getTypes())
    return operands[index];

  // Dialect conversion replaces block signatures before retiring their
  // semantic predecessors. Locate a forwarded handle in the same plane
  // numbering used by the suspension or branch adaptor. Only the conversion
  // worker knows that mapping; a proof on physical IR needs matching types.
  if (!converter || produced)
    return {};
  for (Value value : forwarded) {
    SmallVector<Type, 2> planes;
    if (failed(converter->convertType(value, planes)))
      return {};
    if (index < planes.size())
      return planes.size() == 1 && planes.front() == argument.getType()
                 ? value
                 : Value{};
    index -= planes.size();
  }
  return {};
}

namespace {
// A sparse lattice on the queried SSA/CFG slice: bottom -> constant -> unknown.
// Dependencies are registered with MLIR's solver. Diamonds and cycles share
// their lattice state instead of recursively enumerating predecessor paths.
class HandleConstantState final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  bool initialized = false;
  std::optional<uint64_t> constant;
  ChangeResult join(std::optional<uint64_t> incoming) {
    if (!initialized) {
      initialized = true;
      constant = incoming;
      return ChangeResult::Change;
    }
    if (constant && constant != incoming) {
      constant.reset();
      return ChangeResult::Change;
    }
    return ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override {
    if (constant)
      os << *constant;
    else
      os << "unknown";
  }
};
class HandleConstantDataflow final : public DataFlowAnalysis {
public:
  HandleConstantDataflow(DataFlowSolver &solver, Value query)
      : DataFlowAnalysis(solver), query(query) {}
  LogicalResult initialize(Operation *) override {
    SmallVector<Value> worklist{query};
    DenseSet<Value> seen;
    while (!worklist.empty()) {
      Value value = worklist.pop_back_val();
      if (!seen.insert(value).second)
        continue;
      auto &node = nodes[value];
      APInt literal;
      if (matchPattern(value, m_ConstantInt(&literal)) &&
          literal.getBitWidth() <= 64) {
        node.local = literal.getZExtValue();
        node.leaf = true;
      } else if (auto argument = dyn_cast<BlockArgument>(value)) {
        Block *block = argument.getOwner();
        node.leaf = block->hasNoPredecessors();
        for (Block *predecessor : block->getPredecessors()) {
          Operation *terminator = predecessor->getTerminator();
          auto branch = dyn_cast<BranchOpInterface>(terminator);
          if (!branch) {
            node.leaf = true;
            break;
          }
          for (unsigned successor = 0;
               successor != terminator->getNumSuccessors(); ++successor) {
            if (terminator->getSuccessor(successor) != block)
              continue;
            auto operands = branch.getSuccessorOperands(successor);
            Value incoming = getIncomingHandleOperand(argument, operands);
            if (!incoming) {
              node.leaf = true;
              break;
            }
            node.incoming.push_back(incoming);
          }
          if (node.leaf)
            break;
        }
        if (node.leaf)
          node.incoming.clear();
        else
          llvm::append_range(worklist, node.incoming);
      } else {
        node.leaf = true;
      }
      ProgramPoint *point =
          value.getDefiningOp()
              ? getProgramPointAfter(value.getDefiningOp())
              : getProgramPointBefore(cast<BlockArgument>(value).getOwner());
      points[point].push_back(value);
    }
    for (auto &entry : points)
      if (failed(visit(entry.first)))
        return failure();
    return success();
  }
  LogicalResult visit(ProgramPoint *point) override {
    for (Value value : points.lookup(point)) {
      const auto &node = nodes.find(value)->second;
      bool initialized = node.leaf;
      auto constant = node.local;
      for (Value incoming : node.incoming) {
        auto *state = getOrCreateFor<HandleConstantState>(point, incoming);
        if (!state->initialized)
          continue;
        if (!initialized) {
          initialized = true;
          constant = state->constant;
        } else if (constant != state->constant)
          constant.reset();
      }
      if (initialized) {
        auto *state = getOrCreate<HandleConstantState>(value);
        propagateIfChanged(state, state->join(constant));
      }
    }
    return success();
  }

private:
  struct Node {
    bool leaf = false;
    std::optional<uint64_t> local;
    SmallVector<Value> incoming;
  };
  Value query;
  DenseMap<Value, Node> nodes;
  DenseMap<ProgramPoint *, SmallVector<Value>> points;
};
} // namespace
std::optional<uint64_t> resolveCFGConstantInteger(Value value) {
  // Most native handles are literal descriptors. Do not construct a solver
  // and a program-point graph for each load/store of an already-known value.
  APInt literal;
  if (matchPattern(value, m_ConstantInt(&literal)) &&
      literal.getBitWidth() <= 64)
    return literal.getZExtValue();
  // Only block arguments can forward constants through the CFG. Other
  // producers are deliberately opaque to HandleConstantDataflow as well.
  if (!isa<BlockArgument>(value))
    return std::nullopt;
  DataFlowSolver solver;
  solver.load<HandleConstantDataflow>(value);
  Operation *owner = value.getDefiningOp();
  if (!owner)
    owner = cast<BlockArgument>(value).getOwner()->getParentOp();
  if (failed(solver.initializeAndRun(owner)))
    return std::nullopt;
  auto *state = solver.lookupState<HandleConstantState>(value);
  return state && state->initialized ? state->constant : std::nullopt;
}
bool alignUp(uint64_t value, uint64_t alignment, uint64_t &result) {
  if (value > std::numeric_limits<uint64_t>::max() - (alignment - 1))
    return false;
  result = llvm::alignTo(value, alignment);
  return true;
}

bool containsLogic(Type type) { return analysis::containsFourStateLogic(type); }

std::optional<unsigned> nativeStateWidth(Type type) {
  return analysis::getSimulationStorageBitWidth(type);
}

Type convertProcessType(Type type, MLIRContext *context) {
  if (isa<sim::ContextType, runtime::ContextType,
          runtime::ProcessDescriptorType, runtime::ProcessInstanceType>(type))
    return LLVM::LLVMPointerType::get(context);
  if (sim::isSimulationHandleType(type) || sim::isManagedHandleType(type))
    return IntegerType::get(context, sim::simulationHandleBitWidth);
  if (isa<sim::ArgumentRefType>(type))
    return IntegerType::get(context, 192);
  if (isa<sim::TimeType>(type))
    return IntegerType::get(context, 64);
  return type;
}

SmallVector<Value> flatten(ArrayRef<ValueRange> ranges) {
  SmallVector<Value> values;
  for (ValueRange range : ranges)
    llvm::append_range(values, range);
  return values;
}

Value llvmConstant(OpBuilder &builder, Location location, Type type,
                   uint64_t value) {
  return LLVM::ConstantOp::create(builder, location, type,
                                  builder.getIntegerAttr(type, value));
}

Value entryAlloca(OpBuilder &builder, Location location, Type elementType,
                  uint64_t count, unsigned alignment) {
  Block *insertionBlock = builder.getInsertionBlock();
  assert(insertionBlock && insertionBlock->getParent() &&
         !insertionBlock->getParent()->empty() &&
         "entry allocation requires a function body");
  OpBuilder::InsertionGuard guard(builder);
  builder.setInsertionPointToStart(&insertionBlock->getParent()->front());
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Value countValue =
      llvmConstant(builder, location, builder.getI64Type(), count);
  return LLVM::AllocaOp::create(builder, location, pointer, elementType,
                                countValue, alignment);
}

Value beginTemporary(OpBuilder &builder, Location location, Type elementType,
                     unsigned alignment) {
  Value storage = entryAlloca(builder, location, elementType, 1, alignment);
  LLVM::LifetimeStartOp::create(builder, location, storage);
  return storage;
}

void endTemporary(OpBuilder &builder, Location location, Value storage) {
  LLVM::LifetimeEndOp::create(builder, location, storage);
}

LLVM::LLVMFuncOp defineNBABarrierVariant(ModuleOp module,
                                         LLVM::LLVMFuncOp source,
                                         StringRef name) {
  if (Operation *symbol = module.lookupSymbol(name)) {
    auto existing = cast<LLVM::LLVMFuncOp>(symbol);
    if (!existing.isExternal())
      return existing;
    assert(existing.getFunctionType() == source.getFunctionType() &&
           "a variant is declared with its source's type");
    existing.erase();
  }
  OpBuilder builder(source);
  builder.setInsertionPointAfter(source);
  auto variant = cast<LLVM::LLVMFuncOp>(builder.clone(*source.getOperation()));
  variant.setSymName(name);
  variant.setLinkage(LLVM::Linkage::Internal);
  return variant;
}

Value byteGEP(OpBuilder &builder, Location location, Value base,
              uint64_t offset) {
  // Past a state plane's base or a window of it is another window.
  if (isTypedStatePointer(base))
    return createAddressAt(builder, location, base, Value(), offset);
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Type i8 = builder.getI8Type();
  constexpr uint64_t maxConstantIndex =
      (uint64_t{1} << (LLVM::kGEPConstantBitWidth - 1)) - 1;
  SmallVector<LLVM::GEPArg> indices;
  if (offset <= maxConstantIndex)
    indices.emplace_back(static_cast<int32_t>(offset));
  else
    indices.emplace_back(
        llvmConstant(builder, location, builder.getI64Type(), offset));
  return LLVM::GEPOp::create(builder, location, pointer, i8, base, indices);
}

Value loadAt(OpBuilder &builder, Location location, Value base, uint64_t offset,
             Type type, unsigned alignment) {
  return createLoadAt(builder, location, type, base, Value(), offset,
                      alignment);
}

void storeAt(OpBuilder &builder, Location location, Value base, uint64_t offset,
             Value value, unsigned alignment) {
  createStoreAt(builder, location, value, base, Value(), offset, alignment);
}

Value elementGEP(OpBuilder &builder, Location location, Value base,
                 Type elementType, uint64_t index) {
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  SmallVector<LLVM::GEPArg> indices;
  if (index <= INT32_MAX)
    indices.emplace_back(static_cast<int32_t>(index));
  else
    indices.emplace_back(
        llvmConstant(builder, location, builder.getI64Type(), index));
  return LLVM::GEPOp::create(builder, location, pointer, elementType, base,
                             indices);
}

Value fieldGEP(OpBuilder &builder, Location location, Value base,
               Type structure, uint32_t field) {
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  SmallVector<LLVM::GEPArg> indices{LLVM::GEPArg(0),
                                    LLVM::GEPArg(static_cast<int32_t>(field))};
  return LLVM::GEPOp::create(builder, location, pointer, structure, base,
                             indices);
}

namespace {

Type processInstanceType(MLIRContext *context) {
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = IntegerType::get(context, 32);
  Type i64 = IntegerType::get(context, 64);
  return LLVM::LLVMStructType::getLiteral(
      context, {pointer, pointer, pointer, i64, i64, i64, pointer, i32, i32,
                i32, i32, pointer, pointer, pointer, i32, i32});
}

Type fragmentActionType(MLIRContext *context) {
  Type i32 = IntegerType::get(context, 32);
  Type i64 = IntegerType::get(context, 64);
  return LLVM::LLVMStructType::getLiteral(context,
                                          {i32, i32, i32, i32, i64, i64});
}

} // namespace

Value loadAt(OpBuilder &builder, Location location, Value base,
             ProcessInstanceField field, Type type, unsigned alignment) {
  Value address = fieldGEP(builder, location, base,
                           processInstanceType(builder.getContext()),
                           static_cast<uint32_t>(field));
  return LLVM::LoadOp::create(builder, location, type, address, alignment);
}

void storeAt(OpBuilder &builder, Location location, Value base,
             ProcessInstanceField field, Value value, unsigned alignment) {
  LLVM::StoreOp::create(builder, location, value,
                        fieldGEP(builder, location, base,
                                 processInstanceType(builder.getContext()),
                                 static_cast<uint32_t>(field)),
                        alignment);
}

Value loadAt(OpBuilder &builder, Location location, Value base,
             FragmentActionField field, Type type, unsigned alignment) {
  Value address = fieldGEP(builder, location, base,
                           fragmentActionType(builder.getContext()),
                           static_cast<uint32_t>(field));
  return LLVM::LoadOp::create(builder, location, type, address, alignment);
}

void storeAt(OpBuilder &builder, Location location, Value base,
             FragmentActionField field, Value value, unsigned alignment) {
  LLVM::StoreOp::create(builder, location, value,
                        fieldGEP(builder, location, base,
                                 fragmentActionType(builder.getContext()),
                                 static_cast<uint32_t>(field)),
                        alignment);
}

Value castIntegerWidth(OpBuilder &builder, Location location, Value value,
                       Type target) {
  auto source = cast<IntegerType>(value.getType());
  auto destination = cast<IntegerType>(target);
  if (source.getWidth() == destination.getWidth())
    return value;
  if (source.getWidth() < destination.getWidth())
    return arith::ExtUIOp::create(builder, location, target, value);
  return arith::TruncIOp::create(builder, location, target, value);
}

Value asI64(OpBuilder &builder, Location location, Value value) {
  Type i64 = builder.getI64Type();
  if (isa<LLVM::LLVMPointerType>(value.getType()))
    return LLVM::PtrToIntOp::create(builder, location, i64, value);
  auto integer = cast<IntegerType>(value.getType());
  if (integer.getWidth() == 64)
    return value;
  if (integer.getWidth() < 64)
    return arith::ExtUIOp::create(builder, location, i64, value);
  return arith::TruncIOp::create(builder, location, i64, value);
}

Value resizeNativeInteger(OpBuilder &builder, Location location, Value value,
                          IntegerType result, bool isSigned) {
  auto input = cast<IntegerType>(value.getType());
  if (input == result)
    return value;
  if (input.getWidth() < result.getWidth()) {
    if (isSigned)
      return arith::ExtSIOp::create(builder, location, result, value);
    return arith::ExtUIOp::create(builder, location, result, value);
  }
  return arith::TruncIOp::create(builder, location, result, value);
}

SignedI64Index resizeSignedIndexToI64(OpBuilder &builder, Location location,
                                      Value source) {
  IntegerType i64 = builder.getI64Type();
  auto sourceType = cast<IntegerType>(source.getType());
  Value value = resizeNativeInteger(builder, location, source, i64, true);
  Value representable = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  if (sourceType.getWidth() > i64.getWidth()) {
    Value roundTripped =
        resizeNativeInteger(builder, location, value, sourceType, true);
    representable = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, source, roundTripped);
  }
  return {value, representable};
}

Value insertValue(OpBuilder &builder, Location location, Value aggregate,
                  Value element, int64_t index) {
  return LLVM::InsertValueOp::create(builder, location, aggregate, element,
                                     ArrayRef<int64_t>{index});
}

Value insertValue(OpBuilder &builder, Location location, Value aggregate,
                  Value element, NativeSchedulePlanField field) {
  return insertValue(builder, location, aggregate, element,
                     static_cast<int64_t>(field));
}

void emitNativeStateRetain(OpBuilder &builder, Location location,
                           Value handle) {
  // Native entries run with a live context. For a constant global/static
  // handle, retain only validates its encoding and returns OK: these objects
  // live for the design lifetime and have no automatic reference count.
  // Use the runtime decoder, preserving checks for malformed encodings and
  // all automatic or unresolved handles. Do not infer lifetime from knownness.
  APInt constant;
  if (matchPattern(handle, m_ConstantInt(&constant)) &&
      constant.getBitWidth() == 64) {
    talos_rt_stable_handle_v1 decoded;
    if (talos_rt_stable_handle_decode(constant.getZExtValue(), &decoded) &&
        (decoded.kind == TALOS_RT_STABLE_HANDLE_GLOBAL ||
         decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC))
      return;
  }
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Type i32 = builder.getI32Type();
  Value contextAddress = LLVM::AddressOfOp::create(builder, location, pointer,
                                                   "__talos_current_context");
  Value context =
      LLVM::LoadOp::create(builder, location, pointer, contextAddress, 8);
  Value status =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(builder.getContext(),
                                 NativeRuntimeEntry::NativeStateRetain),
          ValueRange{context, handle})
          .getResult();
  LLVM::CallOp::create(
      builder, location, TypeRange{},
      getNativeRuntimeCallee(builder.getContext(),
                             NativeRuntimeEntry::SchedulerFail),
      ValueRange{context, status});
}

void emitNativeStateRelease(OpBuilder &builder, Location location, Value handle,
                            bool ownerReference) {
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Type i32 = builder.getI32Type();
  Value contextAddress = LLVM::AddressOfOp::create(builder, location, pointer,
                                                   "__talos_current_context");
  Value context =
      LLVM::LoadOp::create(builder, location, pointer, contextAddress, 8);
  Value owner = arith::ConstantOp::create(
      builder, location, i32,
      builder.getI32IntegerAttr(ownerReference ? 1 : 0));
  Value status =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(builder.getContext(),
                                 NativeRuntimeEntry::NativeStateRelease),
          ValueRange{context, handle, owner})
          .getResult();
  LLVM::CallOp::create(
      builder, location, TypeRange{},
      getNativeRuntimeCallee(builder.getContext(),
                             NativeRuntimeEntry::SchedulerFail),
      ValueRange{context, status});
}

std::string managedClassDescriptorName(SymbolRefAttr className) {
  return (className.getRootReference().getValue() + ".__talos_class_descriptor")
      .str();
}

std::string managedMethodThunkName(StringRef methodName) {
  return (methodName + ".__talos_native_thunk").str();
}

std::string managedSynchronousMethodThunkName(StringRef methodName) {
  return (methodName + ".__talos_native_sync_thunk").str();
}

LLVM::GlobalOp makeByteArrayGlobal(ModuleOp module, Location location,
                                   StringRef name, StringRef bytes) {
  MLIRContext *context = module.getContext();
  Type i8 = IntegerType::get(context, 8);
  Type type = LLVM::LLVMArrayType::get(i8, bytes.size());
  OpBuilder builder(context);
  builder.setInsertionPointToStart(module.getBody());
  // LLVM globals accept a StringAttr as the direct initializer for an i8
  // array. Emitting one insertvalue per byte makes construction proportional
  // to every character in every class debug name and creates IR which the
  // translator immediately folds back into the same byte string.
  return LLVM::GlobalOp::create(builder, location, type, true,
                                LLVM::Linkage::Internal, name,
                                builder.getStringAttr(bytes), 1);
}

LLVM::GlobalOp
makeConstantGlobal(ModuleOp module, Location location, Type type,
                   StringRef name, LLVM::Linkage linkage, uint64_t alignment,
                   llvm::function_ref<Value(OpBuilder &)> initializer) {
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToStart(module.getBody());
  auto global = LLVM::GlobalOp::create(builder, location, type, true, linkage,
                                       name, Attribute{}, alignment);
  Block *block = new Block;
  global.getInitializerRegion().push_back(block);
  builder.setInsertionPointToStart(block);
  LLVM::ReturnOp::create(builder, location, initializer(builder));
  return global;
}

LLVM::GlobalOp makeConstantGlobal(ModuleOp module, Location location, Type type,
                                  StringRef name, LLVM::Linkage linkage,
                                  uint64_t alignment, Attribute value) {
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToStart(module.getBody());
  return LLVM::GlobalOp::create(builder, location, type, true, linkage, name,
                                value, alignment);
}

ArrayAttr integerStructAttr(LLVM::LLVMStructType type,
                            ArrayRef<uint64_t> values) {
  assert(type.getBody().size() == values.size() &&
         "one value per struct field");
  SmallVector<Attribute> fields;
  fields.reserve(values.size());
  for (auto [field, value] : llvm::zip_equal(type.getBody(), values))
    fields.push_back(IntegerAttr::get(
        field, APInt(cast<IntegerType>(field).getWidth(), value,
                     /*isSigned=*/false, /*implicitTrunc=*/true)));
  return ArrayAttr::get(type.getContext(), fields);
}

DenseElementsAttr integerArrayAttr(IntegerType elementType,
                                   ArrayRef<uint64_t> values) {
  SmallVector<APInt> elements;
  elements.reserve(values.size());
  for (uint64_t value : values)
    elements.emplace_back(elementType.getWidth(), value, /*isSigned=*/false,
                          /*implicitTrunc=*/true);
  return DenseElementsAttr::get(
      RankedTensorType::get({static_cast<int64_t>(values.size())}, elementType),
      elements);
}

Value emitRealSpanTableGlobal(ModuleOp module, Location location,
                              ArrayRef<sim::RealFieldSpan> spans,
                              OpBuilder &builder) {
  MLIRContext *context = module.getContext();
  Type i64 = IntegerType::get(context, 64);
  Type i32 = IntegerType::get(context, 32);
  Type i16 = IntegerType::get(context, 16);
  auto spanType =
      LLVM::LLVMStructType::getLiteral(context, {i64, i64, i32, i16, i16});
  auto tableType = LLVM::LLVMArrayType::get(spanType, spans.size());
  SmallVector<Attribute> entries;
  entries.reserve(spans.size());
  uint64_t hash = UINT64_C(14695981039346656037);
  auto mix = [&](uint64_t v) {
    hash ^= v;
    hash *= UINT64_C(1099511628211);
  };
  mix(spans.size());
  for (const sim::RealFieldSpan &span : spans) {
    mix(span.bitOffset);
    mix(span.bitStride);
    mix((uint64_t(span.repeatCount) << 32) | (uint64_t(span.flags) << 16) |
        span.bitWidth);
    entries.push_back(integerStructAttr(
        spanType, {span.bitOffset, span.bitStride, span.repeatCount,
                   span.bitWidth, span.flags}));
  }
  ArrayAttr initializer = ArrayAttr::get(context, entries);
  std::string baseName = "__talos_real_spans_" + std::to_string(hash);
  std::string symbolName = baseName;
  for (unsigned suffix = 0;; ++suffix) {
    if (suffix != 0)
      symbolName = baseName + "_" + std::to_string(suffix);
    if (auto existing = module.lookupSymbol<LLVM::GlobalOp>(symbolName)) {
      if (existing.getGlobalType() == tableType &&
          existing.getValueAttr() == initializer)
        return LLVM::AddressOfOp::create(builder, location, existing);
      continue;
    }
    auto global = makeConstantGlobal(module, location, tableType, symbolName,
                                     LLVM::Linkage::Internal, 8, initializer);
    return LLVM::AddressOfOp::create(builder, location, global);
  }
}

LLVM::LLVMFuncOp getOrDeclareGeneratedFunction(ModuleOp module, StringRef name,
                                               Type result,
                                               ArrayRef<Type> arguments) {
  assert(!name.starts_with(kRuntimeSymbolPrefix) &&
         "declare native runtime entries with declareNativeRuntime");
  if (auto existing = module.lookupSymbol<LLVM::LLVMFuncOp>(name))
    return existing;
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToStart(module.getBody());
  return LLVM::LLVMFuncOp::create(
      builder, module.getLoc(), name,
      LLVM::LLVMFunctionType::get(result, arguments, false));
}

void copyNativePartition(Operation *source, Operation *target) {
  if (StringAttr partition = native::get<native::Partition>(source))
    native::set<native::Partition>(target, partition);
}

} // namespace talos::detail
