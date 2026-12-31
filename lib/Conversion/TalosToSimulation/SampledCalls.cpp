//===- SampledCalls.cpp - Functions that read sampled values --------------===//
//
// A function that a sampled value function other than $sampled calls reads the
// sampled values of the static variables, nets and properties outside of it
// (IEEE 1800-2023 16.5.1, 16.9.3). Each such call goes to a copy of the
// function in which these reads, also through ref ports, virtual interfaces and
// object handles, take their value from the Preponed region, from the
// declaration, or from the arguments that hold the values of an earlier tick.
// Reads of default sampled values outside of functions end here too.
//
//===----------------------------------------------------------------------===//

#include "SampledCalls.h"

#include "Detail.h"
#include "LowerUnit.h"
#include "talos/Analysis/EvaluationStorageAnalysis.h"
#include "talos/Dialect/Simulation/SimulationResources.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"

using namespace mlir;

namespace talos::simlowering {

sim::SimFuncOp createSampledFunction(OpBuilder &builder, Location location,
                                     StringRef name, uint64_t scopeID,
                                     FunctionType type,
                                     ArrayRef<DictionaryAttr> argAttrs,
                                     bool isVoid) {
  uint64_t id = stableCodeUnitID((Twine("$sampled_call_fn|") + name).str());
  MLIRContext *context = builder.getContext();
  sim::SimCodeUnitDeclOp::create(
      builder, location, id, scopeID, sim::EntryKind::Function,
      builder.getStringAttr(name), builder.getStringAttr("sampled call"),
      builder.getUnitAttr());
  SmallVector<NamedAttribute> attrs{
      builder.getNamedAttr("internal", builder.getUnitAttr()),
      builder.getNamedAttr("code_unit_id", builder.getI64IntegerAttr(id)),
      builder.getNamedAttr(
          "home_region",
          sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
      builder.getNamedAttr(
          "domain",
          sim::ExecutionDomainAttr::get(context, sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(builder.getStringAttr(name))};
  if (isVoid)
    attrs.push_back(
        sim::named<sim::metadata::VoidFunction>(builder.getUnitAttr()));
  auto function = sim::SimFuncOp::create(
      builder, location, name, type, sim::EntryKind::Function, attrs, argAttrs);
  SymbolTable::setSymbolVisibility(function, SymbolTable::Visibility::Private);
  function.getBody().getBlocks().clear();
  sim::mark<sim::metadata::Lowered>(function);
  return function;
}

static Value isTimeZero(OpBuilder &builder, Location location, Value context) {
  Value now = sim::SimTimeNowOp::create(builder, location, builder.getI64Type(),
                                        context);
  Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
  return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq, now,
                               zero);
}

Value createSampledNetRead(OpBuilder &builder, Location location, Value context,
                           Value source, Type type) {
  Value sampled =
      sim::SimSampledReadOp::create(builder, location, type, context, source);
  // At time zero a net has the default sampled value of its data type
  // (16.5.1), even though its value before the first drive can be Z.
  if (!sim::containsFourStateLeaf(type))
    return sampled;
  Value initial = createDefaultValue(builder, location, type);
  if (!initial)
    return {};
  Value first = isTimeZero(builder, location, context);
  return arith::SelectOp::create(builder, location, first, initial, sampled);
}

/// Only dispatch and interface selection need an instance on a missing
/// tick. A comparison or a value argument sees the declared handle, even
/// when the same load also supplies a receiver (16.5.1).
static void keepReceivers(OpBuilder &builder, Value result, Value context,
                          Value reference) {
  if (!isa<sim::ClassHandleType, sim::VirtualInterfaceType>(result.getType()))
    return;
  Value instance;
  for (OpOperand &use : llvm::make_early_inc_range(result.getUses())) {
    if (use.getOperandNumber() != 0 ||
        !isa<sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
             sim::SimVirtualInterfaceScopeOp>(use.getOwner()))
      continue;
    if (!instance)
      instance = sim::SimSampledReadOp::create(
          builder, result.getLoc(), result.getType(), context, reference);
    use.set(instance);
  }
}

Value createSampledPropertyRead(OpBuilder &builder, Location location,
                                Value context, Value reference,
                                bool isDefault) {
  Type type = cast<sim::ManagedRefType>(reference.getType()).getElementType();
  // The default sampled value of a property that is not static is the one of
  // its type (16.5.1).
  if (isDefault)
    return createDefaultValue(builder, location, type);
  auto field = reference.getDefiningOp<sim::SimClassFieldRefOp>();
  if (!field)
    return {};
  Value object = sim::SimClassSampledOp::create(builder, location,
                                                field.getObject().getType(),
                                                context, field.getObject());
  Value sampled = sim::SimClassFieldRefOp::create(
      builder, location, field.getType(), object, field.getFieldAttr());
  return sim::SimManagedLoadOp::create(builder, location, type, sampled);
}

bool getIncomingHandles(BlockArgument argument,
                        SmallVectorImpl<Value> &handles) {
  Block *block = argument.getOwner();
  for (auto it = block->pred_begin(), end = block->pred_end(); it != end;
       ++it) {
    auto branch = dyn_cast<BranchOpInterface>((*it)->getTerminator());
    Value handle = branch ? branch.getSuccessorOperands(
                                it.getSuccessorIndex())[argument.getArgNumber()]
                          : Value();
    if (!handle)
      return false;
    handles.push_back(handle);
  }
  return true;
}

namespace {

/// Where the reads of a copied function take their values from.
enum class Source {
  /// The Preponed region of the time step.
  Preponed,
  /// The declarations (16.5.1).
  Declared,
  /// Arguments with the values at an earlier tick.
  Arguments,
};

/// A variable or a net. Their numbers are independent.
using Root = std::pair<uint64_t, unsigned>;

bool isView(Operation *op) {
  return isa_and_nonnull<sim::SimRefSubelementOp, sim::SimRefArrayElementOp,
                         sim::SimRefExtractOp, sim::SimRefDynExtractOp,
                         sim::SimNetExtractOp>(op);
}

class SampledCalls {
public:
  explicit SampledCalls(sim::SimDesignOp design)
      : design(design), symbols(design) {}

  LogicalResult run() {
    SmallVector<Operation *> calls;
    SmallVector<sim::SimSampledDefaultOp> defaults;
    SmallVector<sim::SimFuncOp> stubs;
    for (auto function : design.getOps<sim::SimFuncOp>()) {
      if (sim::has<sim::metadata::SampledCallTarget>(function))
        stubs.push_back(function);
      if (function
              .walk([](Operation *op) {
                return isa<sim::SimSampledReadOp, sim::SimSampledDefaultOp>(
                           op) &&
                               getMerged(op->getOperand(1))
                           ? WalkResult::interrupt()
                           : WalkResult::advance();
              })
              .wasInterrupted())
        splitMergedReads(function);
      function.walk([&](Operation *op) {
        if (auto read = dyn_cast<sim::SimSampledDefaultOp>(op))
          defaults.push_back(read);
        else if (sim::has<sim::metadata::ReadsSampledValues>(op) ||
                 sim::has<sim::metadata::ReadsSampledDefaults>(op))
          calls.push_back(op);
        else if (isa<sim::SimClassSampledOp>(op))
          hasSampledProperties = true;
      });
    }
    if (calls.empty() && defaults.empty() && stubs.empty() &&
        !hasSampledProperties)
      return success();

    for (Operation &op : design.getBody().front()) {
      if (auto storage = dyn_cast<sim::SimStorageDeclOp>(op)) {
        storages[storage.getId()] = storage;
        nextStorage = std::max(nextStorage, storage.getId() + 1);
      } else if (auto net = dyn_cast<sim::SimNetDeclOp>(op)) {
        nets[net.getId()] = net;
      }
    }
    for (sim::SimSampledDefaultOp read : defaults) {
      OpBuilder builder(read);
      keepReceivers(builder, read.getResult(), getContext(read),
                    read.getSource());
      Value value = readDeclared(builder, read.getLoc(), read.getSource(),
                                 read.getResult().getType());
      if (!value)
        return failure();
      read.replaceAllUsesWith(value);
      read.erase();
    }
    for (Operation *call : calls) {
      Source source = sim::has<sim::metadata::ReadsSampledValues>(call)
                          ? Source::Preponed
                          : Source::Declared;
      sim::remove<sim::metadata::ReadsSampledValues>(call);
      sim::remove<sim::metadata::ReadsSampledDefaults>(call);
      if (failed(redirect(call, source, {}, {})))
        return failure();
    }
    for (sim::SimFuncOp stub : stubs) {
      auto reads = sim::get<sim::metadata::SampledCallReads>(stub);
      auto target = lookup(sim::get<sim::metadata::SampledCallTarget>(stub));
      sim::remove<sim::metadata::SampledCallTarget>(stub);
      sim::remove<sim::metadata::SampledCallReads>(stub);
      if (!target || target.getBody().empty())
        continue;
      if (failed(fill(stub, target, Source::Arguments, reads)))
        return failure();
    }
    return guardPropertyReads();
  }

private:
  sim::SimFuncOp lookup(FlatSymbolRefAttr name) {
    return name ? symbols.lookup<sim::SimFuncOp>(name.getAttr())
                : sim::SimFuncOp{};
  }

  /// The variable or net that `handle` is a view of.
  std::optional<Root> getRoot(Value handle) {
    while (isView(handle.getDefiningOp()))
      handle = handle.getDefiningOp()->getOperand(0);
    if (auto storage = handle.getDefiningOp<sim::SimContextStorageOp>())
      return Root{storage.getId(), false};
    if (auto net = handle.getDefiningOp<sim::SimContextNetOp>())
      return Root{net.getId(), true};
    DictionaryAttr attrs = getCapture(handle);
    if (!attrs)
      return std::nullopt;
    auto kind = attrs.getAs<sim::CaptureKindAttr>(
        sim::metadata::CaptureKind::getNameStr());
    auto id =
        attrs.getAs<IntegerAttr>(sim::metadata::DescriptorId::getNameStr());
    if (!kind || !id ||
        (kind.getValue() != sim::CaptureKind::Storage &&
         kind.getValue() != sim::CaptureKind::Net))
      return std::nullopt;
    return Root{id.getValue().getZExtValue(),
                kind.getValue() == sim::CaptureKind::Net};
  }

  /// The argument that `handle` is a view of, if predecessors pass handles of
  /// different variables for it, as for a member through a virtual interface.
  static BlockArgument getMerged(Value handle) {
    while (isView(handle.getDefiningOp()))
      handle = handle.getDefiningOp()->getOperand(0);
    auto argument = dyn_cast<BlockArgument>(handle);
    return argument && !argument.getOwner()->isEntryBlock() ? argument
                                                            : BlockArgument();
  }

  /// The attributes of `handle` if it is an argument of a function.
  static DictionaryAttr getCapture(Value handle) {
    auto argument = dyn_cast<BlockArgument>(handle);
    auto function =
        argument ? dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp())
                 : sim::SimFuncOp{};
    if (!function || !argument.getOwner()->isEntryBlock() ||
        argument.getArgNumber() >= function.getNumArguments())
      return {};
    return function.getArgAttrDict(argument.getArgNumber());
  }

  StringRef getName(Root root) {
    if (root.second) {
      auto net = nets.lookup(root.first);
      return net ? net.getHierarchicalName().value_or("") : StringRef();
    }
    auto storage = storages.lookup(root.first);
    return storage ? storage.getHierarchicalName().value_or("") : StringRef();
  }

  static Value getContext(Operation *op) {
    auto function = isa<sim::SimFuncOp>(op)
                        ? cast<sim::SimFuncOp>(op)
                        : op->getParentOfType<sim::SimFuncOp>();
    return function.getBody().front().getArgument(0);
  }

  StringRef getFieldName(sim::SimClassFieldRefOp field) {
    auto declaration = symbols.lookup<sim::SimClassFieldDeclOp>(
        field.getFieldAttr().getAttr());
    return declaration && declaration.getDebugName()
               ? *declaration.getDebugName()
               : field.getField();
  }

  /// Whether a read of `handle` in `function` differs from its sampled value.
  /// A variable that nothing writes always has it, and the variables of the
  /// function itself are not sampled.
  bool isSampled(sim::SimFuncOp function, Value handle) {
    std::optional<Root> root = getRoot(handle);
    if (!root) {
      BlockArgument merged = getMerged(handle);
      SmallVector<Value> handles;
      return merged && (!getIncomingHandles(merged, handles) ||
                        llvm::any_of(handles, [&](Value incoming) {
                          return incoming != merged &&
                                 isSampled(function, incoming);
                        }));
    }
    if (root->second)
      return true;
    auto storage = storages.lookup(root->first);
    if (!storage || sim::has<sim::metadata::NeverWritten>(storage))
      return false;
    auto scope = sim::get<sim::metadata::HierarchicalName>(function);
    StringRef name = storage.getHierarchicalName().value_or("");
    return !scope || !name.consume_front(scope.getValue()) ||
           !name.starts_with(".");
  }

  static bool isLoad(Operation *op) {
    return isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op);
  }

  // Classify the reads once, for both discovery and rewriting. New reads of
  // simulation state must have a rule here before a sampled call can use them.
  enum class Read {
    None,
    Load,
    Transfer,
    Property,
    ObjectCopy,
    Event,
    Call,
    Unknown
  };
  static Read classify(Operation *op) {
    if (isLoad(op))
      return Read::Load;
    if (isa<sim::SimRefCopyOp, sim::SimArgumentRefFromRefOp>(op))
      return Read::Transfer;
    if (isa<sim::SimManagedLoadOp, sim::SimArgumentRefFromManagedOp>(op))
      return Read::Property;
    if (isa<sim::SimClassCopyOp>(op))
      return Read::ObjectCopy;
    if (isa<sim::SimEventTriggeredOp>(op))
      return Read::Event;
    if (isa<sim::SimCallOp, sim::SimClassDirectCallOp,
            sim::SimClassVirtualCallOp>(op))
      return Read::Call;

    auto effects = dyn_cast<MemoryEffectOpInterface>(op);
    if (!effects || !effects.hasEffect<MemoryEffects::Read>())
      return Read::None;
    // References have already been rebound at the call site. Operations
    // on values (including containers and immutable strings) see the sampled
    // operands. Time, process control and history reads have their own rules.
    if (isa<sim::SimArgumentRefLoadOp, sim::SimArgumentRefStoreOp,
            sim::SimReferencePathIndexOp, sim::SimReferencePathAssocOp,
            sim::SimReferencePathStringCharacterOp,
            sim::SimReferencePathAggregateElementOp,
            sim::SimReferencePathAggregateSliceOp, sim::SimSampledReadOp,
            sim::SimSampledDefaultOp, sim::SimClassSampledOp,
            sim::SimClockedSampleReadOp, sim::SimSampledHistoryOp,
            sim::SimTimeNowOp, sim::SimTerminationRequestedOp,
            sim::SimControlEscapePendingOp, sim::SimClassAllocOp,
            sim::SimGCSafepointOp, sim::SimBoxIsTypeOp,
            sim::SimAggregateCreateStringsOp, sim::SimContainerSizeOp,
            sim::SimContainerEqualOp, sim::SimContainerCreateLikeOp,
            sim::SimContainerCreateOp, sim::SimContainerCloneOp,
            sim::SimContainerImportFixedOp, sim::SimContainerExportFixedOp,
            sim::SimContainerExportBitstreamOp, sim::SimContainerReadOp,
            sim::SimContainerWriteOp, sim::SimContainerDeleteOp,
            sim::SimContainerSwapOp, sim::SimContainerEpochOp,
            sim::SimContainerNotifyOwnerOp, sim::SimQueueDeleteOp,
            sim::SimQueuePopOp, sim::SimQueueInsertOp, sim::SimQueuePushBackOp,
            sim::SimAssocCreateOp, sim::SimAssocReadOp, sim::SimAssocTryReadOp,
            sim::SimAssocWriteOp, sim::SimAssocExistsOp,
            sim::SimAssocHasDefaultOp, sim::SimAssocDeleteOp,
            sim::SimAssocSetDefaultOp, sim::SimAssocTraverseOp,
            sim::SimArrayUniqueKeyOp, sim::SimStringLiteralOp,
            sim::SimStringFromPackedOp, sim::SimStringScanSourceOp,
            sim::SimStringConcatOp, sim::SimStringRepeatOp,
            sim::SimStringPutcOp, sim::SimStringSubstrOp,
            sim::SimStringCaseConvertOp, sim::SimStringFormatIntegerOp,
            sim::SimStringFormatRealOp, sim::SimStringOutputFormatOp,
            sim::SimDisplayOp>(op))
      return Read::None;
    SmallVector<MemoryEffects::EffectInstance> reads;
    effects.getEffects<MemoryEffects::Read>(reads);
    for (auto &read : reads)
      if (isa<sim::StorageResource, sim::NetResource, sim::HeapResource,
              sim::SchedulerResource>(read.getResource()))
        return Read::Unknown;
    return Read::None;
  }

  struct ReadOp {
    Operation *op;
    Read kind;
  };

  ArrayRef<ReadOp> getReads(sim::SimFuncOp function) {
    auto entry = plans.try_emplace(function);
    if (entry.second)
      function.walk([&](Operation *op) {
        Read kind = classify(op);
        if (kind != Read::None)
          entry.first->second.push_back({op, kind});
      });
    return entry.first->second;
  }

  /// The functions that `call` can reach, each with its class, derived classes
  /// first.
  SmallVector<std::pair<StringAttr, sim::SimFuncOp>>
  getOverrides(sim::SimClassVirtualCallOp call) {
    indexClasses();
    StringAttr receiver =
        call.getReceiver().getType().getClassName().getLeafReference();
    SmallVector<std::pair<StringAttr, sim::SimFuncOp>> overrides;
    for (sim::SimClassMethodDeclOp method : methods) {
      auto implementation = method.getImplementationAttr();
      if (method.getSignatureId() != call.getSignatureId() || !implementation ||
          method.getSlot() != call.getSlot())
        continue;
      StringAttr owner = method.getOwnerAttr().getAttr();
      auto function = lookup(implementation);
      if (function &&
          (isDerived(owner, receiver) || isDerived(receiver, owner)))
        overrides.emplace_back(owner, function);
    }
    llvm::stable_sort(overrides, [&](const auto &a, const auto &b) {
      return getDepth(a.first) > getDepth(b.first);
    });
    return overrides;
  }

  unsigned getDepth(StringAttr name) {
    unsigned depth = 0;
    for (auto type = classes.lookup(name); type && type.getBaseAttr();
         type = classes.lookup(type.getBaseAttr().getAttr()))
      ++depth;
    return depth;
  }

  /// Whether a call of `function` reads a sampled value.
  bool readsOutside(sim::SimFuncOp function) {
    auto [known, inserted] = readers.try_emplace(function, false);
    if (!inserted)
      return known->second;
    // The calls form a graph with cycles, so look at all that it reaches.
    llvm::SmallSetVector<Operation *, 8> reached;
    reached.insert(function);
    for (size_t i = 0; i < reached.size(); ++i) {
      auto current = cast<sim::SimFuncOp>(reached[i]);
      auto add = [&](sim::SimFuncOp callee) {
        if (callee)
          reached.insert(callee);
      };
      for (auto [op, kind] : getReads(current)) {
        if (kind == Read::Load || kind == Read::Transfer) {
          if (isSampled(current, op->getOperand(0)))
            return readers[function] = true;
          continue;
        }
        if (kind != Read::Call)
          return readers[function] = true;
        for (Value operand : op->getOperands())
          if (isa<sim::RefType>(operand.getType()) &&
              isSampled(current, operand))
            return readers[function] = true;
        if (auto call = dyn_cast<sim::SimCallOp>(op))
          add(lookup(call.getCalleeAttr()));
        else if (auto direct = dyn_cast<sim::SimClassDirectCallOp>(op))
          add(lookup(direct.getCalleeAttr()));
        else
          for (auto &[owner, callee] :
               getOverrides(cast<sim::SimClassVirtualCallOp>(op)))
            add(callee);
      }
    }
    return false;
  }

  /// The copy of `target` with these reads. `extras` are the types of the
  /// arguments with earlier values.
  FailureOr<FlatSymbolRefAttr> specialize(sim::SimFuncOp target, Source source,
                                          ArrayAttr reads, TypeRange extras,
                                          DenseI32ArrayAttr privateArgs) {
    auto &known = copies[{target.getOperation(), static_cast<unsigned>(source),
                          reads, privateArgs}];
    if (known)
      return known;
    std::string name = (target.getSymName() + ".$sampled").str();
    if (source == Source::Declared)
      name = (target.getSymName() + ".$sample_default").str();
    std::string base = name;
    for (unsigned suffix = 0; symbols.lookup(name);)
      name = (base + "." + Twine(++suffix)).str();
    OpBuilder builder(target);
    builder.setInsertionPointAfter(target);
    SmallVector<Type> inputs(target.getArgumentTypes());
    SmallVector<DictionaryAttr> attrs;
    for (unsigned i = 0; i < target.getNumArguments(); ++i)
      attrs.push_back(target.getArgAttrDict(i) ? target.getArgAttrDict(i)
                                               : builder.getDictionaryAttr({}));
    for (Type extra : extras) {
      inputs.push_back(extra);
      attrs.push_back(captureMetadata(builder, sim::CaptureKind::Value));
    }
    auto copy = createSampledFunction(
        builder, target.getLoc(), name, /*scopeID=*/0,
        builder.getFunctionType(inputs, target.getResultTypes()), attrs,
        sim::has<sim::metadata::VoidFunction>(target));
    symbols.insert(copy);
    // Set first: a recursive function calls its own copy.
    known = FlatSymbolRefAttr::get(copy.getSymNameAttr());
    FlatSymbolRefAttr symbol = known;
    if (failed(fill(copy, target, source, reads, privateArgs)))
      return failure();
    return symbol;
  }

  /// Has a call of any kind go to copies of its functions with these reads.
  LogicalResult redirect(Operation *op, Source source, ArrayAttr reads,
                         ValueRange extras, DenseI32ArrayAttr privateArgs = {});

  /// Fills `copy` with the body of `target`, with its reads replaced.
  LogicalResult fill(sim::SimFuncOp copy, sim::SimFuncOp target, Source source,
                     ArrayAttr reads, DenseI32ArrayAttr privateArgs = {});

  /// Moves each read through a merged handle to the predecessors that select
  /// it.
  void splitMergedReads(sim::SimFuncOp function);

  /// Replays the views from its root to `handle` on `base`.
  Value rebase(OpBuilder &builder, Location location, Value handle, Value base);

  Value readDeclared(OpBuilder &builder, Location location, Value handle,
                     Type type);

  /// The first write of a variable, by its declaration.
  struct Initializer {
    /// The operation of the root initializer that makes the write.
    Operation *site;
    /// The operation that makes the value, if it is a constant for the whole
    /// variable.
    Operation *constant;
  };
  void indexInitializers();
  /// The storage that holds a copy of what the declaration of `id` gave it.
  uint64_t getSnapshot(uint64_t id, const Initializer &initializer);

  void
  lowerVirtualCall(sim::SimClassVirtualCallOp call,
                   ArrayRef<FlatSymbolRefAttr> callees,
                   ArrayRef<std::pair<StringAttr, sim::SimFuncOp>> targets);
  bool isDerived(StringAttr name, StringAttr base);
  void indexClasses();

  LogicalResult guardPropertyReads();

  sim::SimDesignOp design;
  SymbolTable symbols;
  llvm::DenseMap<uint64_t, sim::SimStorageDeclOp> storages;
  llvm::DenseMap<uint64_t, sim::SimNetDeclOp> nets;
  uint64_t nextStorage = 0;
  llvm::DenseMap<Operation *, SmallVector<ReadOp>> plans;
  llvm::DenseMap<Operation *, bool> readers;
  llvm::DenseMap<
      std::tuple<Operation *, unsigned, ArrayAttr, DenseI32ArrayAttr>,
      FlatSymbolRefAttr>
      copies;
  std::optional<llvm::DenseMap<uint64_t, Initializer>> initializers;
  llvm::DenseMap<uint64_t, uint64_t> snapshots;
  llvm::DenseMap<StringAttr, sim::SimClassDeclOp> classes;
  SmallVector<sim::SimClassMethodDeclOp> methods;
  bool hasSampledProperties = false;
};

Value SampledCalls::rebase(OpBuilder &builder, Location location, Value handle,
                           Value base) {
  MLIRContext *context = builder.getContext();
  auto refTo = [&](Type type) { return sim::RefType::get(context, type); };
  Operation *view = handle.getDefiningOp();
  if (isView(view)) {
    Value parent = rebase(builder, location, view->getOperand(0), base);
    auto net = dyn_cast<sim::SimNetExtractOp>(view);
    if (!net) {
      IRMapping mapping;
      mapping.map(view->getOperand(0), parent);
      return builder.clone(*view, mapping)->getResult(0);
    }
    Type from = cast<sim::RefType>(parent.getType()).getElementType();
    Type to = net.getType().getElementType();
    if (sim::getPackedWidth(from))
      return sim::SimRefExtractOp::create(builder, location, refTo(to), parent,
                                          net.getLowBitAttr());
    for (unsigned i = 0, n = sim::getAggregateNumElements(from); i < n; ++i) {
      auto element = sim::getAggregateProvenanceSubelement(from, i);
      if (element && element->first == net.getLowBit() &&
          sim::getAggregateElementType(from, i) == to)
        return sim::SimRefSubelementOp::create(
            builder, location, refTo(to), parent,
            builder.getDenseI64ArrayAttr({static_cast<int64_t>(i)}));
    }
    llvm_unreachable("a net view selects packed bits or an element");
  }
  // A captured ref port is a view of the variable that it is connected to.
  DictionaryAttr attrs = getCapture(handle);
  if (!attrs)
    return base;
  if (auto indices = attrs.getAs<DenseI64ArrayAttr>(
          sim::metadata::DescriptorIndices::getNameStr()))
    base = sim::SimRefSubelementOp::create(
        builder, location,
        refTo(attrs
                  .getAs<TypeAttr>(
                      sim::metadata::DescriptorAggregateType::getNameStr())
                  .getValue()),
        base, indices);
  if (auto low = attrs.getAs<IntegerAttr>(
          sim::metadata::DescriptorPackedLow::getNameStr())) {
    Type type = isa<sim::NetType>(handle.getType())
                    ? cast<sim::NetType>(handle.getType()).getElementType()
                    : cast<sim::RefType>(handle.getType()).getElementType();
    base =
        sim::SimRefExtractOp::create(builder, location, refTo(type), base, low);
  }
  return base;
}

void SampledCalls::splitMergedReads(sim::SimFuncOp function) {
  auto getHandle = [](Operation *op) -> OpOperand * {
    if (isLoad(op))
      return &op->getOpOperand(0);
    if (isa<sim::SimSampledReadOp, sim::SimSampledDefaultOp>(op))
      return &op->getOpOperand(1);
    return nullptr;
  };
  SmallVector<Operation *> reads;
  function.walk([&](Operation *op) {
    if (OpOperand *handle = getHandle(op); handle && getMerged(handle->get()))
      reads.push_back(op);
  });
  while (!reads.empty()) {
    Operation *read = reads.pop_back_val();
    Value handle = getHandle(read)->get();
    BlockArgument merged = getMerged(handle);
    SmallVector<Value> incoming;
    if (!getIncomingHandles(merged, incoming) || incoming.empty() ||
        llvm::is_contained(incoming, Value(merged)))
      continue;
    // A constant selection moves too. The index of another one can be unknown
    // in the predecessors, so read the whole variable there.
    SmallVector<Operation *> views;
    for (Operation *view = handle.getDefiningOp(); isView(view);
         view = view->getOperand(0).getDefiningOp())
      views.push_back(view);
    if (llvm::any_of(
            views, [](Operation *view) { return view->getNumOperands() != 1; }))
      views.clear();
    bool isWhole = views.empty();
    Type type = read->getResult(0).getType();
    if (isWhole)
      type = isa<sim::NetType>(merged.getType())
                 ? cast<sim::NetType>(merged.getType()).getElementType()
                 : cast<sim::RefType>(merged.getType()).getElementType();
    Block *block = merged.getOwner();
    unsigned number = merged.getArgNumber();
    SmallVector<std::pair<Block *, unsigned>> edges;
    for (auto it = block->pred_begin(), end = block->pred_end(); it != end;
         ++it)
      edges.emplace_back(*it, it.getSuccessorIndex());
    for (auto [predecessor, successor] : edges) {
      auto branch = cast<BranchOpInterface>(predecessor->getTerminator());
      OpBuilder builder(branch);
      IRMapping mapping;
      mapping.map(merged, branch.getSuccessorOperands(successor)[number]);
      for (Operation *view : llvm::reverse(views))
        builder.clone(*view, mapping);
      if (isWhole)
        mapping.map(handle, mapping.lookup(Value(merged)));
      Operation *moved = builder.clone(*read, mapping);
      moved->getResult(0).setType(type);
      branch.getSuccessorOperands(successor).append(moved->getResult(0));
      if (getMerged(getHandle(moved)->get()))
        reads.push_back(moved);
    }
    Value value = block->addArgument(type, read->getLoc());
    if (handle != merged && isWhole) {
      OpBuilder builder(read);
      Value variable = sim::SimRefAllocOp::create(
          builder, read->getLoc(),
          sim::RefType::get(builder.getContext(), type), value);
      Value part = rebase(builder, read->getLoc(), handle, variable);
      value = sim::SimRefLoadOp::create(builder, read->getLoc(),
                                        read->getResult(0).getType(), part);
    }
    read->replaceAllUsesWith(ValueRange{value});
    read->erase();
  }
}

void SampledCalls::indexInitializers() {
  initializers.emplace();
  for (auto root : design.getOps<sim::SimFuncOp>()) {
    if (root.getEntryKind() != sim::EntryKind::RootInitializer)
      continue;
    auto addStores = [&](Operation *body, Operation *site) {
      body->walk([&](sim::SimRefStoreOp store) {
        std::optional<Root> variable = getRoot(store.getReference());
        if (!variable)
          return;
        Operation *value = store.getValue().getDefiningOp();
        // A constant of a packed array type is a constant number.
        Operation *number = value;
        if (auto packed = dyn_cast_or_null<sim::SimPackedUnflattenOp>(value))
          number = packed->getOperand(0).getDefiningOp();
        bool whole = !isView(store.getReference().getDefiningOp()) && number &&
                     number->hasTrait<OpTrait::ConstantLike>();
        auto [known, inserted] = initializers->try_emplace(
            variable->first, Initializer{site, whole ? value : nullptr});
        // Members with initializers of their own have one store each.
        if (!inserted)
          known->second.constant = nullptr;
        if (site == root)
          known->second.site = store;
      });
    };
    root.walk([&](sim::SimCallOp call) {
      if (sim::SimFuncOp callee = lookup(call.getCalleeAttr()))
        addStores(callee, call);
    });
    addStores(root, root);
  }
}

uint64_t SampledCalls::getSnapshot(uint64_t id,
                                   const Initializer &initializer) {
  auto [known, inserted] = snapshots.try_emplace(id, nextStorage);
  if (!inserted)
    return known->second;
  sim::SimStorageDeclOp variable = storages.lookup(id);
  Location location = variable.getLoc();
  OpBuilder builder(variable);
  builder.setInsertionPointAfter(variable);
  Type type = variable.getType();
  storages[nextStorage] = sim::SimStorageDeclOp::create(
      builder, location, nextStorage, variable.getScopeId(), type,
      sim::Lifetime::Design,
      builder.getStringAttr(Twine(getName({id, false})) + ".$sample_default"),
      builder.getStringAttr("__talos_sample_default"),
      schedule::ComputeObservabilityKindAttr{}, sim::VPITypeSemanticsAttr{});
  builder.setInsertionPointAfter(initializer.site);
  Value context = getContext(initializer.site);
  Type reference = sim::RefType::get(builder.getContext(), type);
  Value from = sim::SimContextStorageOp::create(builder, location, reference,
                                                context, id);
  Value to = sim::SimContextStorageOp::create(builder, location, reference,
                                              context, nextStorage);
  Value value = sim::SimRefLoadOp::create(builder, location, type, from);
  // Later writes of elements change the containers of the variable in place.
  value = sim::cloneSequentialValue(builder, location, value);
  sim::SimRefStoreOp::create(builder, location, value, to);
  return nextStorage++;
}

Value SampledCalls::readDeclared(OpBuilder &builder, Location location,
                                 Value handle, Type type) {
  Value context = getContext(builder.getInsertionBlock()->getParentOp());
  std::optional<Root> root = getRoot(handle);
  if (!initializers)
    indexInitializers();
  auto found = root && !root->second ? initializers->find(root->first)
                                     : initializers->end();
  if (found == initializers->end()) {
    Value value = createDefaultValue(builder, location, type);
    if (!value)
      emitError(location) << "cannot sample the initial value of '"
                          << (root ? getName(*root) : StringRef()) << "'";
    return value;
  }
  const Initializer &initializer = found->second;
  if (initializer.constant &&
      initializer.constant->getResult(0).getType() == type &&
      !isView(handle.getDefiningOp())) {
    IRMapping mapping;
    for (Value number : initializer.constant->getOperands())
      builder.clone(*number.getDefiningOp(), mapping);
    return builder.clone(*initializer.constant, mapping)->getResult(0);
  }
  uint64_t snapshot = getSnapshot(root->first, initializer);
  Value base = sim::SimContextStorageOp::create(
      builder, location,
      sim::RefType::get(builder.getContext(),
                        storages.lookup(root->first).getType()),
      context, snapshot);
  return sim::SimRefLoadOp::create(builder, location, type,
                                   rebase(builder, location, handle, base));
}

LogicalResult SampledCalls::fill(sim::SimFuncOp copy, sim::SimFuncOp target,
                                 Source source, ArrayAttr reads,
                                 DenseI32ArrayAttr privateArgs) {
  IRMapping mapping;
  target.getBody().cloneInto(&copy.getBody(), mapping);
  Block &entry = copy.getBody().front();
  Value context = getContext(copy);
  Location location = copy.getLoc();
  auto refTo = [&](Type type) {
    return sim::RefType::get(copy.getContext(), type);
  };

  // The values at an earlier tick, and variables that hold them, to select
  // from.
  struct Earlier {
    Value value, variable;
  };
  llvm::DenseMap<Root, Earlier> earlier;
  SmallVector<Value> extras;
  OpBuilder setup = OpBuilder::atBlockBegin(&entry);
  if (reads)
    for (DictionaryAttr read : reads.getAsRange<DictionaryAttr>()) {
      Type type = read.getAs<TypeAttr>("type").getValue();
      Value value =
          extras.size() + target.getNumArguments() < entry.getNumArguments()
              ? Value(
                    entry.getArgument(target.getNumArguments() + extras.size()))
              : Value(entry.addArgument(type, location));
      extras.push_back(value);
      Earlier &sample =
          earlier[{read.getAs<IntegerAttr>("id").getValue().getZExtValue(),
                   read.getAs<BoolAttr>("is_net").getValue()}];
      auto indices = read.getAs<DenseI64ArrayAttr>("indices");
      if (!indices) {
        sample.value = value;
        continue;
      }
      if (!sample.variable) {
        Type root = read.getAs<TypeAttr>("root_type").getValue();
        Value initial = createDefaultValue(setup, location, root);
        sample.variable =
            sim::SimRefAllocOp::create(setup, location, refTo(root), initial);
      }
      Value part = sim::SimRefSubelementOp::create(setup, location, refTo(type),
                                                   sample.variable, indices);
      sim::SimRefStoreOp::create(setup, location, value, part);
    }

  auto readSample = [&](OpBuilder &builder, Location location, Value handle,
                        Type type) -> Value {
    std::optional<Root> known = getRoot(handle);
    if (!known) {
      emitError(location) << "cannot sample this selection";
      return {};
    }
    Root root = *known;
    if (source == Source::Declared)
      return readDeclared(builder, location, handle, type);
    if (source == Source::Arguments) {
      auto found = earlier.find(root);
      if (found != earlier.end()) {
        Earlier &sample = found->second;
        if (sample.value && sample.value.getType() == type &&
            !isView(handle.getDefiningOp()))
          return sample.value;
        if (!sample.variable) {
          OpBuilder start = OpBuilder::atBlockBegin(&entry);
          sample.variable = sim::SimRefAllocOp::create(
              start, location, refTo(sample.value.getType()), sample.value);
        }
        return sim::SimRefLoadOp::create(
            builder, location, type,
            rebase(builder, location, handle, sample.variable));
      }
    } else if (sim::getSampledValueWidth(type)) {
      if (root.second)
        return createSampledNetRead(builder, location, context, handle, type);
      return sim::SimSampledReadOp::create(builder, location, type, context,
                                           handle);
    }
    emitError(location) << "cannot sample '" << getName(root) << "'";
    return {};
  };

  // Identify private receivers on the original function before replacing
  // any loads. The evaluation owns allocations reached through branches,
  // returned by helpers or stored in other private objects (16.5.1).
  analysis::DesignOrigins origins(design);
  std::optional<analysis::EvaluationStorageAnalysis> storage;
  auto isPrivate = [&](Value object) {
    while (auto cast = object.getDefiningOp<sim::SimClassCastOp>())
      object = cast.getObject();
    if (auto arg = dyn_cast<BlockArgument>(object);
        arg && arg.getOwner()->isEntryBlock())
      return privateArgs &&
             llvm::is_contained(privateArgs.asArrayRef(), arg.getArgNumber());
    if (object.getDefiningOp<sim::SimClassAllocOp>())
      return true;
    if (!storage)
      storage.emplace(target, origins);
    return storage->isPrivateObject(object);
  };

  // Have all that reads a variable load it: a copy, and a call that passes it
  // by ref, which then gets a variable of its own.
  struct Pending {
    Operation *op;
    Read kind;
    DenseI32ArrayAttr bindings;
  };
  SmallVector<Pending> work;
  for (auto [original, kind] : getReads(target)) {
    if (kind == Read::Load)
      continue;
    Operation *op = mapping.lookup(original);
    DenseI32ArrayAttr bindings;
    if (kind == Read::ObjectCopy &&
        isPrivate(cast<sim::SimClassCopyOp>(original).getSource()))
      continue;
    if (kind == Read::Property) {
      auto field =
          original->getOperand(0).getDefiningOp<sim::SimClassFieldRefOp>();
      if (field && isPrivate(field.getObject()))
        continue;
    } else if (kind == Read::Call) {
      SmallVector<int32_t> args;
      // A method has an implicit context argument before its receiver.
      unsigned offset = isa<sim::SimCallOp>(op) ? 0 : 1;
      for (auto [i, operand] : llvm::enumerate(original->getOperands()))
        if (isa<sim::ClassHandleType>(operand.getType()) && isPrivate(operand))
          args.push_back(i + offset);
      if (!args.empty())
        bindings = DenseI32ArrayAttr::get(copy.getContext(), args);
    }
    if (kind != Read::Transfer)
      work.push_back({op, kind, bindings});
    if (kind != Read::Transfer && kind != Read::Call)
      continue;
    OpBuilder builder(op);
    auto load = [&](Value handle) -> Value {
      return sim::SimRefLoadOp::create(
          builder, op->getLoc(),
          cast<sim::RefType>(handle.getType()).getElementType(), handle);
    };
    if (auto move = dyn_cast<sim::SimRefCopyOp>(op)) {
      if (!isSampled(target, move.getSource()))
        continue;
      sim::SimRefStoreOp::create(builder, op->getLoc(), load(move.getSource()),
                                 move.getDestination());
      op->erase();
      continue;
    }
    auto call = dyn_cast<sim::SimCallOp>(op);
    auto direct = dyn_cast<sim::SimClassDirectCallOp>(op);
    sim::SimFuncOp callee = call     ? lookup(call.getCalleeAttr())
                            : direct ? lookup(direct.getCalleeAttr())
                                     : sim::SimFuncOp{};
    for (OpOperand &operand : op->getOpOperands()) {
      unsigned index = operand.getOperandNumber() + (call ? 0 : 1);
      if (!isa<sim::RefType>(operand.get().getType()) ||
          !isSampled(target, operand.get()) ||
          (callee && !callee.getBody().empty() &&
           index < callee.getNumArguments() &&
           getRoot(callee.getArgument(index))))
        continue;
      Value value = load(operand.get());
      operand.set(sim::SimRefAllocOp::create(builder, op->getLoc(),
                                             refTo(value.getType()), value));
    }
  }
  splitMergedReads(copy);

  // Copies, arguments and merged references may have introduced new
  // loads. Rebind these before changing any of their users.
  SmallVector<Operation *> loads;
  copy.walk([&](Operation *op) {
    if (isLoad(op) && isSampled(target, op->getOperand(0)))
      loads.push_back(op);
  });
  for (Operation *op : loads) {
    OpBuilder builder(op);
    Value result = op->getResult(0);
    Value handle = op->getOperand(0);
    if (source == Source::Declared)
      keepReceivers(builder, result, context, handle);
    Value value = readSample(builder, op->getLoc(), handle, result.getType());
    if (!value)
      return failure();
    result.replaceAllUsesWith(value);
    op->erase();
  }
  for (auto [op, kind, bindings] : work) {
    OpBuilder builder(op);
    Location loc = op->getLoc();
    switch (kind) {
    case Read::None:
    case Read::Load:
    case Read::Transfer:
      llvm_unreachable("already handled");
    case Read::ObjectCopy:
      return emitError(loc) << "cannot sample a copy of an external object";
    case Read::Unknown:
      return emitError(loc) << "cannot sample '" << op->getName() << "'";
    case Read::Call: {
      if (failed(redirect(op, source, reads, extras, bindings)))
        return failure();
      break;
    }
    case Read::Event:
      // A tick sampler runs in Postponed (16.5.1). Only the missing
      // tick needs a replacement.
      if (source == Source::Arguments)
        return emitError(loc)
               << "cannot sample 'triggered' through an automatic argument";
      if (source == Source::Declared) {
        Value value = arith::ConstantIntOp::create(builder, loc, 0, 1);
        op->getResult(0).replaceAllUsesWith(value);
        op->erase();
      }
      break;
    case Read::Property: {
      auto field = op->getOperand(0).getDefiningOp<sim::SimClassFieldRefOp>();
      if (!field)
        return emitError(loc) << "cannot sample this property";
      Value value;
      if (source != Source::Arguments)
        value = createSampledPropertyRead(builder, loc, context, field,
                                          source == Source::Declared);
      if (!value)
        return emitError(loc)
               << "cannot sample '" << getFieldName(field) << "'";
      if (source == Source::Preponed)
        hasSampledProperties = true;
      if (isa<sim::SimArgumentRefFromManagedOp>(op)) {
        Value variable = sim::SimRefAllocOp::create(
            builder, loc, refTo(value.getType()), value);
        value = sim::SimArgumentRefFromRefOp::create(
            builder, loc, op->getResult(0).getType(), variable);
      }
      op->getResult(0).replaceAllUsesWith(value);
      op->erase();
      if (field.use_empty())
        field.erase();
      break;
    }
    }
  }
  return success();
}

LogicalResult SampledCalls::redirect(Operation *op, Source source,
                                     ArrayAttr reads, ValueRange extras,
                                     DenseI32ArrayAttr privateArgs) {
  auto getCopy = [&](sim::SimFuncOp callee) -> FailureOr<FlatSymbolRefAttr> {
    return specialize(callee, source, reads, TypeRange(extras), privateArgs);
  };
  sim::remove<sim::metadata::VpiCallSite>(op);
  if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
    auto targets = getOverrides(call);
    if (targets.empty())
      return emitError(op->getLoc())
             << "cannot sample the values that this method reads";
    if (llvm::none_of(
            llvm::make_second_range(targets),
            [&](sim::SimFuncOp function) { return readsOutside(function); }))
      return success();
    SmallVector<FlatSymbolRefAttr> callees;
    for (auto &[owner, function] : targets) {
      auto symbol = getCopy(function);
      if (failed(symbol))
        return failure();
      callees.push_back(*symbol);
    }
    call.getArgumentsMutable().append(extras);
    lowerVirtualCall(call, callees, targets);
    return success();
  }
  auto call = dyn_cast<sim::SimCallOp>(op);
  auto direct = dyn_cast<sim::SimClassDirectCallOp>(op);
  auto callee = lookup(call ? call.getCalleeAttr() : direct.getCalleeAttr());
  if (!callee || !readsOutside(callee))
    return success();
  auto symbol = getCopy(callee);
  if (failed(symbol))
    return failure();
  if (call) {
    call.setCalleeAttr(*symbol);
    call.getOperandsMutable().append(extras);
  } else {
    direct.setCalleeAttr(*symbol);
    direct.getArgumentsMutable().append(extras);
  }
  return success();
}

void SampledCalls::lowerVirtualCall(
    sim::SimClassVirtualCallOp call, ArrayRef<FlatSymbolRefAttr> callees,
    ArrayRef<std::pair<StringAttr, sim::SimFuncOp>> targets) {
  Location location = call.getLoc();
  Block *before = call->getBlock();
  Block *after = before->splitBlock(std::next(call->getIterator()));
  SmallVector<Location> locations(call.getNumResults(), location);
  for (auto [result, argument] :
       llvm::zip_equal(call.getResults(),
                       after->addArguments(call.getResultTypes(), locations)))
    result.replaceAllUsesWith(argument);
  Value receiver = call.getReceiver();
  SmallVector<Value> arguments(call.getArguments());
  OpBuilder builder(call);
  auto convert = [&](Value value, Type type) -> Value {
    if (value.getType() == type)
      return value;
    return sim::SimClassCastOp::create(builder, location, type, value);
  };
  auto emitCall = [&](FlatSymbolRefAttr symbol, sim::SimFuncOp function) {
    ArrayRef<Type> inputs = function.getArgumentTypes();
    auto handle = llvm::find_if(
        inputs, [](Type type) { return isa<sim::ClassHandleType>(type); });
    Value object = convert(receiver, *handle);
    auto direct = sim::SimClassDirectCallOp::create(builder, location,
                                                    function.getResultTypes(),
                                                    symbol, object, arguments);
    SmallVector<Value> results;
    for (auto [value, argument] :
         llvm::zip_equal(direct.getResults(), after->getArguments()))
      results.push_back(convert(value, argument.getType()));
    cf::BranchOp::create(builder, location, after, results);
  };
  for (auto [index, symbol] : llvm::enumerate(callees)) {
    auto [owner, function] = targets[index];
    if (index + 1 != callees.size()) {
      Value matches = sim::SimClassIsInstanceOp::create(
          builder, location, builder.getI1Type(), receiver,
          FlatSymbolRefAttr::get(owner));
      Block *hit = builder.createBlock(after);
      Block *miss = builder.createBlock(after);
      builder.setInsertionPointAfter(matches.getDefiningOp());
      cf::CondBranchOp::create(builder, location, matches, hit, miss);
      builder.setInsertionPointToEnd(hit);
      emitCall(symbol, function);
      builder.setInsertionPointToEnd(miss);
      continue;
    }
    emitCall(symbol, function);
  }
  call.erase();
}

void SampledCalls::indexClasses() {
  if (!classes.empty())
    return;
  sim::forEachDesignOp(design, [&](sim::SimClassDeclOp type) {
    classes[type.getSymNameAttr()] = type;
  });
  sim::forEachDesignOp(design, [&](sim::SimClassMethodDeclOp method) {
    methods.push_back(method);
  });
}

bool SampledCalls::isDerived(StringAttr name, StringAttr base) {
  for (auto type = classes.lookup(name); type;
       type = type.getBaseAttr() ? classes.lookup(type.getBaseAttr().getAttr())
                                 : sim::SimClassDeclOp{})
    if (type.getSymNameAttr() == base)
      return true;
  return false;
}

// The first tick can itself be at time zero. A nonstatic property then
// has its type default, even with a property initializer (16.5.1). Branch
// around the load: the handle at time zero may itself be null.
LogicalResult SampledCalls::guardPropertyReads() {
  if (!hasSampledProperties)
    return success();
  // Only the private copies made for Preponed reads can take an extra
  // argument. Virtual calls to them have already become direct calls.
  DenseMap<StringAttr, SmallVector<Operation *>> callers;
  for (auto &[key, name] : copies)
    if (std::get<1>(key) == static_cast<unsigned>(Source::Preponed))
      callers.try_emplace(name.getAttr());

  SmallVector<Operation *> users;
  design.walk([&](Operation *op) {
    if (auto load = dyn_cast<sim::SimManagedLoadOp>(op)) {
      auto field = load.getReference().getDefiningOp<sim::SimClassFieldRefOp>();
      if (field && field.getObject().getDefiningOp<sim::SimClassSampledOp>())
        users.push_back(load);
      return;
    }
    FlatSymbolRefAttr callee;
    if (auto call = dyn_cast<sim::SimCallOp>(op))
      callee = call.getCalleeAttr();
    else if (auto direct = dyn_cast<sim::SimClassDirectCallOp>(op))
      callee = direct.getCalleeAttr();
    else
      return;
    auto found = callers.find(callee.getAttr());
    if (found != callers.end())
      found->second.push_back(op);
  });

  // Follow the calls outwards from the reads. Give each copy its argument
  // before visiting its callers so recursive calls pass it straight through.
  // A function cannot suspend. In a process a suspension ends its block,
  // so share the query only within that block.
  DenseMap<Block *, Value> tests;
  SmallVector<std::pair<sim::SimManagedLoadOp, Value>> loads;
  for (size_t i = 0; i < users.size(); ++i) {
    Operation *user = users[i];
    auto function = user->getParentOfType<sim::SimFuncOp>();
    Block *entry = function.getEntryKind() == sim::EntryKind::Function
                       ? &function.getBody().front()
                       : user->getBlock();
    Value &first = tests[entry];
    OpBuilder builder = OpBuilder::atBlockBegin(entry);
    if (!first) {
      auto found = callers.find(function.getSymNameAttr());
      if (found == callers.end()) {
        first = isTimeZero(builder, user->getLoc(), getContext(user));
      } else {
        auto attrs = captureMetadata(builder, sim::CaptureKind::Value);
        if (failed(function.insertArgument(function.getNumArguments(),
                                           builder.getI1Type(), attrs,
                                           user->getLoc())))
          return failure();
        first = function.getArguments().back();
        llvm::append_range(users, found->second);
      }
    }
    if (auto load = dyn_cast<sim::SimManagedLoadOp>(user)) {
      loads.emplace_back(load, first);
    } else if (auto call = dyn_cast<sim::SimCallOp>(user)) {
      call.getOperandsMutable().append(first);
      if (auto attrs = call.getArgAttrsAttr()) {
        SmallVector<Attribute> expanded(attrs.getValue());
        expanded.push_back(builder.getDictionaryAttr({}));
        call.setArgAttrsAttr(builder.getArrayAttr(expanded));
      }
    } else {
      cast<sim::SimClassDirectCallOp>(user).getArgumentsMutable().append(first);
    }
  }

  for (auto [load, first] : loads) {
    Location loc = load.getLoc();
    Block *before = load->getBlock();
    Block *read = before->splitBlock(load->getIterator());
    Block *join = read->splitBlock(std::next(load->getIterator()));
    Value result = join->addArgument(load.getType(), loc);
    load.replaceAllUsesWith(result);
    OpBuilder builder = OpBuilder::atBlockEnd(before);
    Block *initial = builder.createBlock(read);
    Value value = createDefaultValue(builder, loc, load.getType());
    if (!value)
      return emitError(loc) << "cannot sample this property at time zero";
    cf::BranchOp::create(builder, loc, join, value);
    builder.setInsertionPointToEnd(before);
    cf::CondBranchOp::create(builder, loc, first, initial, read);
    builder.setInsertionPointToEnd(read);
    cf::BranchOp::create(builder, loc, join, load.getResult());
  }
  return success();
}

} // namespace

} // namespace talos::simlowering

namespace talos {

#define GEN_PASS_DEF_TALOSSIMMATERIALIZESAMPLEDCALLSPASS
#include "talos/Conversion/Passes.h.inc"

namespace {
class TalosSimMaterializeSampledCallsPass
    : public impl::TalosSimMaterializeSampledCallsPassBase<
          TalosSimMaterializeSampledCallsPass> {
  void runOnOperation() override {
    if (failed(simlowering::SampledCalls(getOperation()).run()))
      signalPassFailure();
  }
};
} // namespace

} // namespace talos
