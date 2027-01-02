//===- SimulationProcessOps.cpp - Process, call, and reference op verifiers
//===//
//
// SimFuncOp parsing/printing/verification, calls and observers, DPI, spawn and
// control ops, aggregate and union access, and the memory-slot promotion and
// destructuring interfaces for reference allocations.
//
//===----------------------------------------------------------------------===//

#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "SimulationVerifiers.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/ClockedSample.h"
#include "talos/Dialect/Simulation/SimulationArrayCompare.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include "mlir/Interfaces/FunctionImplementation.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/ADT/bit.h"

#include <algorithm>
#include <limits>
#include <optional>

using namespace mlir;

static std::optional<unsigned> getOverrideBitWidth(Type type) {
  return talos::sim::getSimulationStorageBitWidth(type);
}

namespace talos::sim {

void SimFuncOp::build(OpBuilder &builder, OperationState &state, StringRef name,
                      FunctionType type, EntryKind entryKind,
                      ArrayRef<NamedAttribute> attrs,
                      ArrayRef<DictionaryAttr> argAttrs) {
  state.addAttribute(SymbolTable::getSymbolAttrName(),
                     builder.getStringAttr(name));
  state.addAttribute(getFunctionTypeAttrName(state.name), TypeAttr::get(type));
  state.addAttribute(getEntryKindAttrName(state.name),
                     EntryKindAttr::get(builder.getContext(), entryKind));
  state.attributes.append(attrs.begin(), attrs.end());
  if (!argAttrs.empty())
    state.addAttribute(getArgAttrsAttrName(state.name),
                       builder.getArrayAttr(SmallVector<Attribute>(
                           argAttrs.begin(), argAttrs.end())));
  Region *body = state.addRegion();
  // Construct the entry block without changing the caller's insertion point.
  // Function builders are routinely invoked while populating their enclosing
  // symbol table; using OpBuilder::createBlock here would redirect subsequent
  // sibling creation into this function body.
  body->push_back(new Block());
  Block *entry = &body->front();
  SmallVector<Location> locations(type.getNumInputs(), state.location);
  entry->addArguments(type.getInputs(), locations);
}

ParseResult SimFuncOp::parse(OpAsmParser &parser, OperationState &result) {
  auto &builder = parser.getBuilder();
  auto &props = result.getOrAddProperties<Properties>();
  (void)impl::parseOptionalVisibilityKeyword(parser, result.attributes);
  if (parser.parseSymbolName(props.sym_name))
    return failure();
  SmallVector<OpAsmParser::Argument> args;
  SmallVector<DictionaryAttr> resultAttrs;
  SmallVector<Type> results;
  bool variadic = false;
  if (function_interface_impl::parseFunctionSignatureWithArguments(
          parser, false, args, variadic, results, resultAttrs))
    return failure();
  SmallVector<Type> inputs;
  for (const auto &arg : args)
    inputs.push_back(arg.type);
  props.function_type = TypeAttr::get(builder.getFunctionType(inputs, results));
  call_interface_impl::addArgAndResultAttrs(
      builder, result, args, resultAttrs, getArgAttrsAttrName(result.name),
      getResAttrsAttrName(result.name));

  if (succeeded(parser.parseOptionalLess())) {
    DictionaryAttr dict;
    if (parser.parseAttribute(dict) || parser.parseGreater())
      return failure();
    for (NamedAttribute attr : dict) {
      StringRef name = attr.getName().getValue();
      if (!llvm::is_contained(getAttributeNames(), name) ||
          name == "sym_name" || name == "sym_visibility" ||
          name == "arg_attrs" || name == "res_attrs" || name == "function_type")
        return parser.emitError(parser.getNameLoc(), "unexpected function property ")
               << name;
      result.addAttribute(attr.getName(), attr.getValue());
    }
  }
  NamedAttrList discardable;
  if (parser.parseOptionalAttrDictWithKeyword(discardable))
    return failure();
  for (NamedAttribute attr : discardable) {
    if (llvm::is_contained(getAttributeNames(), attr.getName().getValue()))
      return parser.emitError(parser.getNameLoc(), "expected function property in <{...}>: ")
             << attr.getName();
    result.addAttribute(attr.getName(), attr.getValue());
  }
  Region *body = result.addRegion();
  auto loc = parser.getCurrentLocation();
  if (auto parsed = parser.parseOptionalRegion(*body, args); parsed.has_value()) {
    if (failed(*parsed))
      return failure();
    if (body->empty())
      return parser.emitError(loc, "expected non-empty function body");
  }
  return success();
}

void SimFuncOp::print(OpAsmPrinter &printer) {
  printer << ' ';
  if (auto visibility = getSymVisibility())
    printer << *visibility << ' ';
  printer.printSymbolName(getSymName());
  function_interface_impl::printFunctionSignature(
      printer, *this, getArgumentTypes(), false, getResultTypes());
  printer << ' ';
  printProperties(getContext(), printer, getProperties(),
                  {"sym_name", "sym_visibility", "function_type", "arg_attrs",
                   "res_attrs"});
  printer.printOptionalAttrDictWithKeyword(
      (*this)->getDiscardableAttrDictionary().getValue());
  if (!getBody().empty()) {
    printer << ' ';
    printer.printRegion(getBody(), /*printEntryBlockArgs=*/false);
  }
}

static SimCodeUnitDeclOp findVPICodeUnit(SimDesignOp design, uint64_t id) {
  for (auto unit : design.getOps<SimCodeUnitDeclOp>())
    if (unit.getId() == id)
      return unit;
  return {};
}

/// The lexical code unit of `unit`. An outlined fork branch is internal and
/// keeps its source ownership through its exact statement-origin binding.
static uint64_t vpiLexicalCodeUnit(SimDesignOp design, SimCodeUnitDeclOp unit) {
  uint64_t lexical = unit.getId();
  if (unit.getInternal())
    for (auto origin : design.getOps<SimVPIThreadOriginBindingOp>())
      if (origin.getCodeUnitId() == unit.getId())
        for (auto statement : design.getOps<SimStatementDeclOp>())
          if (statement.getId() == origin.getStatementId() &&
              statement.getCodeUnitId())
            lexical = *statement.getCodeUnitId();
  return lexical;
}

/// Native outlining and eval specialization create internal execution helpers
/// without thread-origin bindings. A frame describes a source activation
/// (IEEE 1800-2023 37.43 detail 1). The runtime uses its retained unit to
/// resolve the lexical scope and its statement and automatic declarations.
/// Copying the instructions to a helper leaves all those identities intact.
static bool isVPIExecutionHelper(SimDesignOp design, SimCodeUnitDeclOp unit) {
  return unit.getInternal() &&
         llvm::none_of(design.getOps<SimVPIThreadOriginBindingOp>(),
                       [&](SimVPIThreadOriginBindingOp origin) {
                         return origin.getCodeUnitId() == unit.getId();
                       });
}

static LogicalResult verifyVPILocalBinding(Operation *operation,
                                           SimFuncOp function,
                                           FlatSymbolRefAttr reference,
                                           Type valueType,
                                           SymbolTableCollection &symbols) {
  auto local =
      symbols.lookupNearestSymbolFrom<SimVPILocalDeclOp>(operation, reference);
  if (!local)
    return operation->emitOpError(
        "declaration must name a simulation.vpi_local.decl");
  if (valueType != local.getValueType())
    return operation->emitOpError(
        "automatic reference type must match its local declaration");
  auto design = operation->getParentOfType<SimDesignOp>();
  if (!function || !design || !function.getCodeUnitId())
    return operation->emitOpError(
        "requires an exact executable code-unit owner");
  if (*function.getCodeUnitId() == local.getCodeUnitId())
    return success();
  // Outlined forks retain original source ownership through their exact
  // statement-origin binding. No execution helper invents a lexical scope:
  // the binding belongs to a source frame the helper carries.
  SimCodeUnitDeclOp executable =
      findVPICodeUnit(design, *function.getCodeUnitId());
  if (executable) {
    if (!isVPIExecutionHelper(design, executable)) {
      if (vpiLexicalCodeUnit(design, executable) == local.getCodeUnitId())
        return success();
    } else if (function
                   .walk([&](SimVPIFrameEnterOp enter) {
                     if (enter.getStatementId() != local.getStatementScopeId())
                       return WalkResult::advance();
                     SimCodeUnitDeclOp source =
                         findVPICodeUnit(design, enter.getCodeUnitId());
                     return source && vpiLexicalCodeUnit(design, source) ==
                                          local.getCodeUnitId()
                                ? WalkResult::interrupt()
                                : WalkResult::advance();
                   })
                   .wasInterrupted()) {
      return success();
    }
  }
  return operation->emitOpError(
      "local declaration belongs to a different lexical code unit");
}

LogicalResult verifyUnitBindings(SimFuncOp function) {
  if (!sim::get<sim::metadata::Bindings>(function))
    return success();
  SymbolTableCollection symbols;
  return verifyUnitBindings(function, symbols);
}

LogicalResult verifyUnitBindings(SimFuncOp function,
                                 SymbolTableCollection &localSymbols) {
  // The simulation dialect verifies that the bindings are an array.
  ArrayAttr bindings = sim::get<sim::metadata::Bindings>(function);
  if (!bindings)
    return success();

  FunctionType type = function.getFunctionType();
  enum class ProviderKind { Direct, Descriptor, FormalLocal, Local, Constant };
  struct PathState {
    std::optional<unsigned> provider;
    std::optional<ProviderKind> providerKind;
    bool formalCopiesOut = false;
    std::optional<unsigned> staticFormalStorage;
    std::optional<unsigned> lvalueOnly;
    std::optional<unsigned> copyOutDestination;
  };
  llvm::StringMap<PathState> paths;
  SmallVector<std::optional<unsigned>> argumentBindings(type.getNumInputs());
  std::optional<unsigned> returnBinding;
  llvm::DenseSet<Attribute> localDeclarations;
  llvm::DenseSet<uint64_t> driverNodes;
  auto verifyLocal = [&](FlatSymbolRefAttr reference,
                         Type valueType) -> LogicalResult {
    if (!reference)
      return success();
    if (failed(verifyVPILocalBinding(function, function, reference, valueType,
                                     localSymbols)))
      return failure();
    // Binding paths are private execution keys; the exact declaration symbol
    // carries identity even when unnamed scopes share a public hierarchy.
    if (!localDeclarations.insert(reference).second)
      return function.emitOpError("duplicates a VPI local declaration binding");
    return success();
  };

  auto claimProvider = [&](StringRef path, unsigned index,
                           ProviderKind kind) -> LogicalResult {
    PathState &state = paths[path];
    if (state.provider) {
      // A static formal may have descriptor-backed storage. Preparation emits
      // the formal first and its persistent storage second for copy-in.
      bool staticStorage =
          (function.getEntryKind() == EntryKind::Task &&
           (kind == ProviderKind::Direct || kind == ProviderKind::Descriptor)) ||
          (function.getEntryKind() == EntryKind::Function &&
           kind == ProviderKind::Descriptor);
      if (staticStorage &&
          state.providerKind == ProviderKind::FormalLocal &&
          !state.staticFormalStorage) {
        state.staticFormalStorage = index;
        return success();
      }
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entries #" << *state.provider << " and #" << index
             << ": both provide the source value for path '" << path << "'";
    }
    state.provider = index;
    state.providerKind = kind;
    return success();
  };

  for (auto [index, binding] : llvm::enumerate(bindings)) {
    if (auto descriptor = dyn_cast<DescriptorBindingAttr>(binding)) {
      if (!isa<RefType>(descriptor.getType()))
        return function.emitOpError()
               << "has malformed " << sim::metadata::Bindings::getNameStr()
               << " entry #" << index
               << ": descriptor binding requires a storage type";
      if (failed(claimProvider(descriptor.getPath().getValue(), index,
                               ProviderKind::Descriptor)))
        return failure();
      continue;
    }
    if (auto local = dyn_cast<LocalBindingAttr>(binding)) {
      if (failed(verifyLocal(local.getVpiLocal(), local.getType())))
        return failure();
      if (failed(claimProvider(local.getPath().getValue(), index,
                               ProviderKind::Local)))
        return failure();
      if (local.getIsReturn()) {
        if (function.getEntryKind() != EntryKind::Function)
          return function.emitOpError()
                 << "has malformed " << sim::metadata::Bindings::getNameStr()
                 << " entry #" << index
                 << ": only a function may have a return-local binding";
        if (returnBinding)
          return function.emitOpError()
                 << "has malformed " << sim::metadata::Bindings::getNameStr()
                 << " entries #" << *returnBinding << " and #" << index
                 << ": multiple local bindings are marked as the function "
                    "return";
        returnBinding = index;
      }
      continue;
    }
    if (auto driver = dyn_cast<DriverBindingAttr>(binding)) {
      if (!driverNodes.insert(driver.getLvalueNode()).second)
        return function.emitOpError()
               << "has malformed " << sim::metadata::Bindings::getNameStr()
               << " entry #" << index << ": lvalue node "
               << driver.getLvalueNode() << " has two driver bindings";
      continue;
    }
    if (auto constant = dyn_cast<ConstantBindingAttr>(binding)) {
      if (failed(claimProvider(constant.getPath().getValue(), index,
                               ProviderKind::Constant)))
        return failure();
      continue;
    }
    auto argument = dyn_cast<ArgumentBindingAttr>(binding);
    if (!argument)
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entry #" << index
             << ": expected an argument, descriptor, driver, local, or "
                "constant binding";
    if (argument.getArgument() >= type.getNumInputs())
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entry #" << index << ": argument index "
             << argument.getArgument() << " is outside the function signature";
    if (argument.getArgument() == 0)
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entry #" << index
             << ": context argument cannot carry a source binding";

    unsigned argumentIndex = argument.getArgument();
    if (argumentBindings[argumentIndex]) {
      // A driver several sites share, such as a clocking output's, binds
      // each site's node to its one argument.
      auto first =
          cast<ArgumentBindingAttr>(bindings[*argumentBindings[argumentIndex]]);
      if (argument.getKind() == UnitArgumentKind::LValueOnly &&
          first.getKind() == UnitArgumentKind::LValueOnly &&
          first.getPath() == argument.getPath() && first.getLvalueNode() &&
          argument.getLvalueNode() &&
          first.getLvalueNode() != argument.getLvalueNode() &&
          isa<DriverType>(type.getInput(argumentIndex)))
        continue;
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entries #" << *argumentBindings[argumentIndex] << " and #"
             << index << ": both bind function argument #" << argumentIndex;
    }
    argumentBindings[argumentIndex] = index;

    Type argumentType = type.getInput(argument.getArgument());
    if (failed(verifyLocal(argument.getVpiLocal(), argumentType)))
      return failure();
    StringRef path = argument.getPath().getValue();
    PathState &state = paths[path];
    switch (argument.getKind()) {
    case UnitArgumentKind::Direct:
      if (isa<ContextType>(argumentType))
        return function.emitOpError()
               << "has malformed " << sim::metadata::Bindings::getNameStr()
               << " entry #" << index
               << ": direct binding cannot target a context argument";
      if (failed(claimProvider(path, index, ProviderKind::Direct)))
        return failure();
      break;
    case UnitArgumentKind::LValueOnly:
      if (!isa<RefType, ArgumentRefType, NetType, DriverType>(argumentType))
        return function.emitOpError()
               << "has malformed " << sim::metadata::Bindings::getNameStr()
               << " entry #" << index
               << ": lvalue-only binding requires a storage, net, or driver "
                  "argument";
      state.lvalueOnly = index;
      break;
    case UnitArgumentKind::FormalLocal:
      if (!isNormalizedValueType(argumentType))
        return function.emitOpError()
               << "has malformed " << sim::metadata::Bindings::getNameStr()
               << " entry #" << index
               << ": formal-local binding requires a normalized value "
                  "argument";
      if (failed(claimProvider(path, index, ProviderKind::FormalLocal)))
        return failure();
      state.formalCopiesOut = argument.getCopyOut();
      break;
    case UnitArgumentKind::CopyOutDestination:
      if (!isa<RefType>(argumentType))
        return function.emitOpError()
               << "has malformed " << sim::metadata::Bindings::getNameStr()
               << " entry #" << index
               << ": copy-out destination requires a storage argument";
      if (state.copyOutDestination)
        return function.emitOpError()
               << "has malformed " << sim::metadata::Bindings::getNameStr()
               << " entries #" << *state.copyOutDestination << " and #" << index
               << ": multiple copy-out destinations bind path '" << path << "'";
      state.copyOutDestination = index;
      break;
    }
  }

  for (const auto &entry : paths) {
    StringRef path = entry.getKey();
    const PathState &state = entry.getValue();
    if (state.lvalueOnly && state.providerKind &&
        *state.providerKind != ProviderKind::Direct)
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entry #" << *state.lvalueOnly << ": lvalue-only path '"
             << path << "' conflicts with a non-direct value binding";
    if (state.copyOutDestination &&
        (!state.providerKind ||
         *state.providerKind != ProviderKind::FormalLocal ||
         !state.formalCopiesOut))
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entry #" << *state.copyOutDestination
             << ": copy-out destination path '" << path
             << "' requires a copy-out formal-local binding";
    if (state.copyOutDestination && function.getEntryKind() != EntryKind::Task)
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entry #" << *state.copyOutDestination
             << ": copy-out destination bindings are valid only on tasks";
    if (function.getEntryKind() == EntryKind::Task && state.formalCopiesOut &&
        !state.copyOutDestination)
      return function.emitOpError()
             << "has malformed " << sim::metadata::Bindings::getNameStr()
             << " entry #" << *state.provider << ": task copy-out formal path '"
             << path << "' requires a destination binding";
  }
  return success();
}

// A function pass may verify its own body while another worker rewrites a
// callee. Checking VPI locals needs the symbol table owner and all of its
// functions at a consistent revision.
LogicalResult SimFuncOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyUnitBindings(*this, symbols);
}

LogicalResult SimFuncOp::verify() {
  FunctionType type = getFunctionType();
  if (getDomain() == ExecutionDomain::Program &&
      getHomeRegion() != EventRegion::Reactive &&
      !(getEntryKind() == EntryKind::Final &&
        getHomeRegion() == EventRegion::Active))
    return emitOpError(
        "program-domain code units must have reactive home region, except "
        "final procedures which must have active home region");
  if (getDomain() == ExecutionDomain::Design &&
      getHomeRegion() != EventRegion::Active &&
      getHomeRegion() != EventRegion::Observed &&
      getHomeRegion() != EventRegion::Reactive &&
      getHomeRegion() != EventRegion::Postponed)
    return emitOpError(
        "design-domain code units must have active, observed, reactive, or "
        "postponed home region");
  if (getHomeRegion() == EventRegion::Observed) {
    WalkResult noDelay = getBody().walk([&](SimSuspendDelayOp operation) {
      operation.emitOpError("is not permitted in an observed-region code unit");
      return WalkResult::interrupt();
    });
    if (noDelay.wasInterrupted())
      return failure();
  }
  if (getCodeUnitIdAttr() &&
      failed(verifyNonnegative(*this, getCodeUnitIdAttr(), "code-unit ID")))
    return failure();
  if (type.getNumInputs() == 0 || !isa<ContextType>(type.getInput(0)))
    return emitOpError("first argument must be !simulation.context");
  for (Type input : type.getInputs()) {
    if (!isa<ContextType, RefType, ArgumentRefType, NetType, DriverType,
             EventType, ProcessType, ManagedRefType, IntegerType, LogicType,
             TimeType, ManagedWatchType, CovergroupHandleType,
             VirtualInterfaceType, ChandleType, DPIOpenArrayType>(input) &&
        !isManagedHandleType(input) && !isa<FloatType>(input) &&
        !isAggregateType(input))
      return emitOpError() << "contains non-normalized argument type " << input;
    if (auto integer = dyn_cast<IntegerType>(input);
        integer && !integer.isSignless())
      return emitOpError("builtin integer arguments must be signless");
  }
  for (Type result : type.getResults()) {
    if (!isa<IntegerType, LogicType, TimeType, EventType, ProcessType,
             ManagedRefType, ArgumentRefType, CovergroupHandleType,
             VirtualInterfaceType, ChandleType, DPIOpenArrayType>(result) &&
        !isManagedHandleType(result) && !isa<FloatType>(result) &&
        !isAggregateType(result))
      return emitOpError() << "contains non-normalized result type " << result;
    if (auto integer = dyn_cast<IntegerType>(result);
        integer && !integer.isSignless())
      return emitOpError("builtin integer results must be signless");
  }

  bool zeroTimeResultEntry = getEntryKind() == EntryKind::Function ||
                             getEntryKind() == EntryKind::Observer;
  if (!zeroTimeResultEntry && !type.getResults().empty())
    return emitOpError("process and root entries must not return values");
  if (getEntryKind() == EntryKind::RootInitializer && type.getNumInputs() != 1)
    return emitOpError("root initializer accepts only the context argument");
  if (getEntryKind() == EntryKind::Observer) {
    if (type.getNumResults() != 1)
      return emitOpError("observer entry must return one scalar result");
    Type result = type.getResult(0);
    if (::talos::schedule::has<::talos::schedule::Field::OverrideEvaluator>(
            getOperation())) {
      if (!getSimulationStorageBitWidth(result))
        return emitOpError(
            "override evaluator must return one fixed executable result");
    } else if (!isa<IntegerType, LogicType, FloatType>(result)) {
      return emitOpError("observer entry must return one scalar result");
    }
  }
  if (getEntryKind() == EntryKind::Function ||
      getEntryKind() == EntryKind::Observer) {
    // Only the time-controlled statements are illegal in a SystemVerilog
    // function. Nonblocking assignment, nonblocking event trigger, and
    // `fork ... join_none` are all legal there and consume no simulation
    // time, so they stay representable and are handled by the schedule.
    WalkResult blocking = getBody().walk([&](Operation *op) {
      if (isa<SimSuspendDelayOp, SimSuspendChangeOp, SimSuspendEdgeOp,
              SimSuspendEdgeIffOp, SimSuspendAnyOp, SimSuspendClockSetOp,
              SimSuspendEventOp, SimSuspendEventOrderOp, SimSuspendMailboxOp,
              SimSuspendSemaphoreOp, SimSuspendObserveOp, SimSuspendForeverOp,
              SimSuspendAwaitOp, SimSuspendJoinOp, SimSuspendChildrenOp>(op)) {
        op->emitOpError(getEntryKind() == EntryKind::Function
                            ? "is not permitted in a zero-time function entry"
                            : "is not permitted in a zero-time observer entry");
        return WalkResult::interrupt();
      }
      if (getEntryKind() == EntryKind::Observer &&
          isa<SimTaskCallOp, SimClassVirtualTaskCallOp>(op)) {
        op->emitOpError("task calls are not permitted in an observer entry");
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    if (blocking.wasInterrupted())
      return failure();
  }

  ArrayAttr argAttrs = getArgAttrsAttr();
  if (!argAttrs || argAttrs.size() != type.getNumInputs())
    return emitOpError(
        "requires one argument metadata dictionary per argument");
  for (auto [index, attr] : llvm::enumerate(argAttrs)) {
    auto dictionary = dyn_cast<DictionaryAttr>(attr);
    std::optional<CaptureKind> kind = getCaptureKind(dictionary);
    if (!kind)
      return emitOpError() << "argument #" << index
                           << " requires simulation.capture_kind metadata";
    if (index == 0 && *kind != CaptureKind::Context)
      return emitOpError("argument #0 must have context capture metadata");
    if (index != 0 && *kind == CaptureKind::Context)
      return emitOpError() << "argument #" << index
                           << " cannot have context capture metadata";
    bool needsDescriptor =
        *kind == CaptureKind::Storage || *kind == CaptureKind::Net ||
        *kind == CaptureKind::Driver || *kind == CaptureKind::Event;
    auto descriptor = dictionary.getAs<IntegerAttr>(
        sim::metadata::DescriptorId::getNameStr());
    if (needsDescriptor && !descriptor)
      return emitOpError() << "argument #" << index
                           << " requires simulation.descriptor_id metadata";
    if (!needsDescriptor && descriptor)
      return emitOpError() << "argument #" << index
                           << " must not have descriptor metadata";
    if (descriptor && descriptor.getValue().isNegative())
      return emitOpError() << "argument #" << index
                           << " has a negative descriptor ID";
    if (descriptor && descriptor.getValue().getBitWidth() > 64)
      return emitOpError() << "argument #" << index
                           << " has a descriptor ID wider than 64 bits";
  }
  return success();
}

LogicalResult SimReturnOp::verify() {
  auto function = (*this)->getParentOfType<SimFuncOp>();
  if (!function)
    return emitOpError("must be nested in simulation.func");
  if (getOperandTypes() != function.getFunctionType().getResults())
    return emitOpError(
        "operand types must match the enclosing function results");
  return success();
}

LogicalResult SimCallOp::verify() {
  Operation *parent = getOperation()->getParentOp();
  if (!getOperation()->getParentOfType<SimFuncOp>() &&
      (!parent || (parent->getName().getStringRef() != "func.func" &&
                   parent->getName().getStringRef() != "llvm.func")))
    return emitOpError("must be nested in simulation.func");
  return success();
}

namespace {
struct VPIProbeOwner {
  SimFuncOp function;
  SimDesignOp design;
  SimCodeUnitDeclOp unit;
  uint64_t lexicalID;
};
FailureOr<VPIProbeOwner> vpiProbeOwner(Operation *operation) {
  auto function = operation->getParentOfType<SimFuncOp>();
  auto design = operation->getParentOfType<SimDesignOp>();
  if (!function || !design || !function.getCodeUnitId()) {
    operation->emitOpError("requires an exact executable code-unit owner");
    return failure();
  }
  SimCodeUnitDeclOp unit = findVPICodeUnit(design, *function.getCodeUnitId());
  if (!unit) {
    operation->emitOpError("executable owner has no code-unit declaration");
    return failure();
  }
  return VPIProbeOwner{function, design, unit, vpiLexicalCodeUnit(design, unit)};
}

LogicalResult verifyVPIProbeStatement(Operation *operation, SimDesignOp design,
                                     uint64_t lexicalID, uint64_t id,
                                     bool requireScope) {
  for (auto statement : design.getOps<SimStatementDeclOp>()) {
    if (statement.getId() != id)
      continue;
    if (statement.getCodeUnitId() != lexicalID)
      return operation->emitOpError(
          "statement belongs to a different lexical code unit");
    if (requireScope && !statement.getIsScope().value_or(false))
      return operation->emitOpError("frame origin must name a statement scope");
    return success();
  }
  return operation->emitOpError("references an unknown statement ID");
}

LogicalResult verifyVPIProbeStatement(Operation *operation, uint64_t id,
                                     bool requireScope) {
  auto owner = vpiProbeOwner(operation);
  if (failed(owner))
    return failure();
  return verifyVPIProbeStatement(operation, owner->design, owner->lexicalID, id,
                                 requireScope);
}
} // namespace

LogicalResult
SimVPICallPrepareOp::verifySymbolUses(SymbolTableCollection &symbols) {
  auto call =
      symbols.lookupNearestSymbolFrom<SimVPICallDeclOp>(*this, getCallAttr());
  if (!call)
    return emitOpError("call must name a simulation.vpi_call.decl");
  auto owner = vpiProbeOwner(*this);
  if (failed(owner))
    return failure();
  if (call.getCodeUnitId() != owner->lexicalID)
    return emitOpError("call belongs to a different lexical code unit");
  auto *edge = reflection::findVPITraversal(
      static_cast<uint32_t>(reflection::VPIObjectKind::Frame),
      static_cast<uint32_t>(reflection::VPIRelationKind::OriginRel),
      reflection::VPITraversalMode::Handle);
  if (!edge ||
      !reflection::vpiObjectSetContains(edge->targets, call.getVpiKind()))
    return emitOpError("call kind cannot be a procedural frame origin");
  return success();
}

LogicalResult
SimVPIFrameEnterForeignOp::verifySymbolUses(SymbolTableCollection &symbols) {
  auto owner = vpiProbeOwner(*this);
  auto call =
      symbols.lookupNearestSymbolFrom<SimVPICallDeclOp>(*this, getCallAttr());
  if (failed(owner))
    return failure();
  if (!call || call.getCodeUnitId() != owner->lexicalID)
    return emitOpError("foreign entry requires its exact lexical source call");
  using Kind = reflection::VPIObjectKind;
  bool task = call.getVpiKind() == static_cast<uint32_t>(Kind::TaskCall) ||
              call.getVpiKind() == static_cast<uint32_t>(Kind::MethodTaskCall);
  bool function =
      call.getVpiKind() == static_cast<uint32_t>(Kind::FuncCall) ||
      call.getVpiKind() == static_cast<uint32_t>(Kind::MethodFuncCall);
  if (!task && !function)
    return emitOpError("foreign entry call kind cannot be a frame origin");
  if (getCodeUnitId() <= 0 || (call.getCalleeCodeUnitId() &&
                               *call.getCalleeCodeUnitId() != getCodeUnitId()))
    return emitOpError("foreign entry disagrees with the source call target");
  for (auto unit : owner->design.getOps<SimCodeUnitDeclOp>())
    if (unit.getId() == getCodeUnitId()) {
      if (unit.getCodeUnitKind() != EntryKind::Function ||
          !dpi::has<dpi::Import>(unit))
        return emitOpError(
            "foreign entry requires an imported Function ABI code unit");
      if (vpiCallableSourceKind(unit) !=
          (task ? EntryKind::Task : EntryKind::Function))
        return emitOpError(
            "foreign entry source task/function kind disagrees with its call");
      bool bound =
          llvm::any_of(owner->design.getOps<SimVPICodeUnitScopeBindingOp>(),
                       [&](auto binding) {
                         return binding.getCodeUnitId() == getCodeUnitId();
                       });
      return bound ? success()
                   : emitOpError("foreign entry requires an exact public "
                                 "source scope binding");
    }
  return emitOpError("foreign entry references an unknown code unit");
}

namespace {
FailureOr<uint64_t> vpiResolutionTarget(Operation *operation, uint64_t id) {
  auto owner = vpiProbeOwner(operation);
  if (failed(owner))
    return failure();
  SimNetDeclOp net;
  for (auto candidate : owner->design.getOps<SimNetDeclOp>())
    if (candidate.getId() == id)
      net = candidate;
  if (!net) {
    operation->emitOpError("references an unknown resolution net ID");
    return failure();
  }
  auto nettype =
      net.getNettypeAttr()
          ? SymbolTable::lookupNearestSymbolFrom<SimVPINettypeDeclOp>(
                net, net.getNettypeAttr())
          : SimVPINettypeDeclOp{};
  auto anchor =
      nettype && nettype.getResolutionFunctionAttr()
          ? SymbolTable::lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
                nettype, nettype.getResolutionFunctionAttr())
          : SimVPIObjectAnchorOp{};
  uint64_t target = 0;
  if (anchor &&
      anchor.getVpiKind() ==
          static_cast<uint32_t>(reflection::VPIObjectKind::Function)) {
    if (auto backing = anchor.getBackingAttr()) {
      if (backing.getKind() == VPIObjectBackingKind::CodeUnit)
        target = backing.getId().getValue().getZExtValue();
    } else {
      for (auto binding : owner->design.getOps<SimVPICodeUnitScopeBindingOp>())
        if (binding.getSourceAttr().getValue() == anchor.getSymName())
          target = binding.getCodeUnitId();
    }
  }
  if (!target) {
    operation->emitOpError("net requires an exact resolution-function binding");
    return failure();
  }
  for (auto unit : owner->design.getOps<SimCodeUnitDeclOp>())
    if (unit.getId() == target && unit.getCodeUnitKind() == EntryKind::Function)
      return target;
  operation->emitOpError("resolution target must be a function code unit");
  return failure();
}
} // namespace

LogicalResult
SimVPIResolutionPrepareOp::verifySymbolUses(SymbolTableCollection &) {
  if (getNetIdAttr().getValue().isNegative())
    return emitOpError("net ID must be nonnegative");
  return success(succeeded(vpiResolutionTarget(*this, getNetId())));
}

LogicalResult
SimVPIFrameEnterPreparedOp::verifySymbolUses(SymbolTableCollection &) {
  if (failed(verifyPositive(*this, getCodeUnitIdAttr(), "code-unit ID")))
    return failure();
  auto owner = vpiProbeOwner(*this);
  if (failed(owner))
    return failure();
  if (owner->unit.getId() != getCodeUnitId())
    return emitOpError("entry must name its exact executable code unit");
  if (owner->unit.getCodeUnitKind() !=
      (getIsTask() ? EntryKind::Task : EntryKind::Function))
    return emitOpError("entry task/function kind disagrees with its code unit");
  return success();
}

LogicalResult SimVPIFrameEnterOp::verifySymbolUses(SymbolTableCollection &) {
  if (failed(verifyPositive(*this, getCodeUnitIdAttr(), "code-unit ID")))
    return failure();
  auto owner = vpiProbeOwner(*this);
  if (failed(owner))
    return failure();
  // The entry retains its source activation when its body is copied. In
  // particular, a fork retains the thread-origin binding of the original unit.
  uint64_t lexicalID = owner->lexicalID;
  if (owner->unit.getId() != getCodeUnitId()) {
    SimCodeUnitDeclOp source = findVPICodeUnit(owner->design, getCodeUnitId());
    if (!source || !isVPIExecutionHelper(owner->design, owner->unit) ||
        isVPIExecutionHelper(owner->design, source))
      return emitOpError("entry must name its exact executable code unit or "
                         "the source unit copied into its execution helper");
    lexicalID = vpiLexicalCodeUnit(owner->design, source);
  }
  if (getStatementIdAttr()) {
    if (failed(verifyPositive(*this, getStatementIdAttr(), "statement ID")))
      return failure();
    return verifyVPIProbeStatement(*this, owner->design, lexicalID,
                                   *getStatementId(), true);
  }
  return success();
}

LogicalResult SimVPICallObservationOp::verify() {
  Operation *call = (*this)->getPrevNode();
  if (!call || !isa<SimCallOp, SimClassDirectCallOp, SimClassVirtualCallOp,
                    SimDPICallOp>(call))
    return emitOpError("must immediately follow a synchronous call");
  if (getObserved().empty())
    return emitOpError("requires at least one observed reference");
  if (getEndingTargets().size() != getObserved().size())
    return emitOpError("requires one ending-target inventory per observation");
  for (Attribute attribute : getEndingTargets()) {
    auto targets = dyn_cast<DenseI64ArrayAttr>(attribute);
    if (!targets || llvm::any_of(targets.asArrayRef(),
                                 [](int64_t target) { return target <= 0; }))
      return emitOpError("ending targets must be positive control identities");
  }
  return success();
}

LogicalResult
SimVPIFrameCheckpointOp::verifySymbolUses(SymbolTableCollection &) {
  if (failed(verifyNonnegative(*this, getStatementIdAttr(), "statement ID")))
    return failure();
  if (!getStatementId())
    return success();
  return verifyVPIProbeStatement(*this, getStatementId(), false);
}

LogicalResult verifyVPICallSite(Operation *operation,
                                SymbolTableCollection &symbols, bool isTask) {
  auto reference = sim::get<metadata::VpiCallSite>(operation);
  if (!reference)
    return success();
  auto declaration =
      symbols.lookupNearestSymbolFrom<SimVPICallDeclOp>(operation, reference);
  if (!declaration)
    return operation->emitOpError(
        "VPI call site must name a simulation.vpi_call.decl");
  using ObjectKind = reflection::VPIObjectKind;
  auto kind = static_cast<ObjectKind>(declaration.getVpiKind());
  bool taskKind = kind == ObjectKind::TaskCall ||
                  kind == ObjectKind::MethodTaskCall ||
                  kind == ObjectKind::SysTaskCall;
  if (taskKind != isTask)
    return operation->emitOpError(
        "VPI call site task/function kind disagrees with executable call");
  if (isa<SimClassVirtualCallOp, SimClassVirtualTaskCallOp>(operation) &&
      !declaration.getIsIndirect())
    return operation->emitOpError(
        "virtual executable call requires an indirect VPI call site");
  if (auto declaredCallee = declaration.getCalleeCodeUnitId();
      declaredCallee && !declaration.getIsIndirect()) {
    if (auto calleeRef =
            operation->getAttrOfType<FlatSymbolRefAttr>("callee")) {
      auto callee =
          symbols.lookupNearestSymbolFrom<SimFuncOp>(operation, calleeRef);
      if (!callee || callee.getCodeUnitId() != declaredCallee)
        return operation->emitOpError(
            "VPI direct call target disagrees with the executable code unit");
    }
  }
  return success();
}

LogicalResult
SimVPIFrameBindOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyVPILocalBinding(
      *this, (*this)->getParentOfType<SimFuncOp>(), getDeclarationAttr(),
      getReference().getType().getElementType(), symbols);
}

LogicalResult SimCallOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (failed(verifyVPICallSite(*this, symbolTable, false)))
    return failure();
  auto callee = symbolTable.lookupNearestSymbolFrom<SimFuncOp>(getOperation(),
                                                               getCalleeAttr());
  if (auto net = sim::get<metadata::VpiResolutionNet>(*this)) {
    if (sim::has<metadata::VpiCallSite>(*this))
      return emitOpError("net resolution call cannot also name a source call");
    auto target = vpiResolutionTarget(*this, net.getInt());
    if (failed(target))
      return failure();
    if (!callee || callee.getCodeUnitId() != *target)
      return emitOpError(
          "net resolution call target disagrees with its nettype");
  }
  if (!callee || (callee.getEntryKind() != EntryKind::Function &&
                  callee.getEntryKind() != EntryKind::Observer))
    return emitOpError("callee must name a sibling function or observer entry");
  if (getOperandTypes() != callee.getFunctionType().getInputs() ||
      getResultTypes() != callee.getFunctionType().getResults())
    return emitOpError("operand and result types must match callee signature");
  if (callee.getEntryKind() == EntryKind::Observer && hasSnapshotMask(callee))
    return emitOpError(
        "snapshot mask evaluators may only run as snapshot samplers");
  return success();
}

Operation::operand_range SimObserverBindOp::getCaptures() {
  size_t count = getCaptureCountAttr().getValue().isNegative()
                     ? 0
                     : std::min<uint64_t>(getCaptureCount(), getNumOperands());
  return getValues().take_front(count);
}

Operation::operand_range SimObserverBindOp::getDependencies() {
  size_t count = getCaptureCountAttr().getValue().isNegative()
                     ? 0
                     : std::min<uint64_t>(getCaptureCount(), getNumOperands());
  return getValues().drop_front(count);
}

LogicalResult SimObserverBindOp::verify() {
  if (getCaptureCountAttr().getValue().isNegative() ||
      static_cast<uint64_t>(getCaptureCount()) > getNumOperands())
    return emitOpError("capture count exceeds the operand inventory");
  for (Value capture : getCaptures()) {
    Type type = capture.getType();
    Type element;
    if (isa<CovergroupHandleType>(type))
      continue;
    if (isManagedHandleType(type))
      continue;
    // A two-state value read when the binding was made; see
    // TALOS_RT_OBSERVER_CAPTURE_VALUE.
    if (auto integer = dyn_cast<IntegerType>(type)) {
      if (integer.getWidth() > 64)
        return emitOpError("value captures must be at most 64 bits wide");
      continue;
    }
    if (auto reference = dyn_cast<ArgumentRefType>(type))
      element = reference.getElementType();
    else if (auto reference = dyn_cast<RefType>(type))
      element = reference.getElementType();
    else if (auto net = dyn_cast<NetType>(type))
      element = net.getElementType();
    else if (auto driver = dyn_cast<DriverType>(type))
      element = driver.getElementType();
    else if (isa<EventType>(type))
      continue;
    else
      return emitOpError(
          "captures must use storage, net, driver, named-event, covergroup, "
          "or managed handles, or two-state values");
    // IEEE 1800-2023 9.4.2 allows an event expression to select a member of an
    // aggregate as long as the expression itself reduces to a singular value,
    // so a capture may name the whole aggregate the evaluator indexes into.
    // Only the observer's result has to be singular, and its type carries that.
    if (!isManagedHandleType(element) &&
        !isa<FloatType, ProcessType, VirtualInterfaceType, EventType,
             CovergroupHandleType>(element) &&
        !getPackedWidth(element) && !isAggregateType(element))
      return emitOpError(
          "captured handles must refer to packed, floating, process, "
          "aggregate, virtual-interface, event, covergroup, or managed "
          "values");
  }
  for (Value dependency : getDependencies())
    if (!isa<RefType, ArgumentRefType, NetType, EventType, ManagedWatchType>(
            dependency.getType()))
      return emitOpError(
          "dependencies must be storage, argument-ref, net, named-event, or "
          "managed-watch handles");
  if (auto converted = getDirectSignalConvertedCountAttr()) {
    if (converted.getValue().isNegative() ||
        converted.getValue().getZExtValue() > getDependencies().size())
      return emitOpError(
          "direct converted signal count exceeds the dependency inventory");
    for (Value dependency :
         getDependencies().take_front(converted.getValue().getZExtValue()))
      if (!isa<RefType, NetType>(dependency.getType()))
        return emitOpError(
            "direct converted signal dependencies must be storage or net "
            "handles");
  }
  if (::talos::schedule::has<::talos::schedule::Field::EventPrimary>((*this))) {
    if (getDirectSignalConvertedCountAttr())
      return emitOpError(
          "event-primary bindings cannot carry direct signal dependencies");
    auto observer = cast<ObserverType>(getResult().getType());
    auto integer = dyn_cast<IntegerType>(observer.getResultType());
    if (!integer || integer.getWidth() != 1 ||
        llvm::none_of(getDependencies(), [](Value dependency) {
          return isa<EventType>(dependency.getType());
        }))
      return emitOpError(
          "event-primary bindings must return i1 and depend on an event");
  }
  return success();
}

LogicalResult
SimObserverBindOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  auto evaluator = symbolTable.lookupNearestSymbolFrom<SimFuncOp>(
      getOperation(), getEvaluatorAttr());
  if (!evaluator || evaluator.getEntryKind() != EntryKind::Observer)
    return emitOpError("evaluator must name a sibling observer entry");
  FunctionType type = evaluator.getFunctionType();
  if (type.getNumInputs() == 0 || !isa<ContextType>(type.getInput(0)))
    return emitOpError("observer evaluator is missing its context argument");
  if (getCaptures().getTypes() != type.getInputs().drop_front())
    return emitOpError(
        "capture types must match evaluator arguments after context");
  if (type.getNumResults() != 1 ||
      type.getResult(0) != getResult().getType().getResultType())
    return emitOpError("result type must match the evaluator result");
  if (hasSnapshotMask(evaluator))
    for (OpOperand &use : getResult().getUses()) {
      auto registration = dyn_cast<SimEventSnapshotRegisterOp>(use.getOwner());
      // The same token may occupy several roles. Only the sampler operand
      // (after context and the event inventory) runs with a qualified mask.
      if (!registration ||
          use.getOperandNumber() != registration.getValues().size())
        return emitOpError(
            "snapshot mask evaluator must bind only a snapshot sampler");
    }
  return success();
}

Operation::operand_range SimTaskCallOp::getArguments() {
  size_t count = getArgumentCountAttr().getValue().isNegative()
                     ? 0
                     : std::min<uint64_t>(getArgumentCount(), getNumOperands());
  return getValues().take_front(count);
}

Operation::operand_range SimTaskCallOp::getContinuationOperands() {
  size_t count = getArgumentCountAttr().getValue().isNegative()
                     ? 0
                     : std::min<uint64_t>(getArgumentCount(), getNumOperands());
  return getValues().drop_front(count);
}

MutableOperandRange SimTaskCallOp::getContinuationOperandsMutable() {
  unsigned count =
      getArgumentCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getArgumentCount(), getNumOperands());
  return MutableOperandRange(getOperation(), count, getNumOperands() - count);
}

LogicalResult SimTaskCallOp::verify() {
  auto function = getOperation()->getParentOfType<SimFuncOp>();
  if (!function)
    return emitOpError("must be nested in simulation.func");
  if (function.getEntryKind() == EntryKind::Function)
    return emitOpError("is not permitted in a zero-time function entry");
  if (getArgumentCountAttr().getValue().isNegative() ||
      static_cast<uint64_t>(getArgumentCount()) > getNumOperands())
    return emitOpError("argument count exceeds the operand inventory");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}

LogicalResult
SimTaskCallOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  if (failed(verifyVPICallSite(*this, symbolTable, true)))
    return failure();
  auto callee = symbolTable.lookupNearestSymbolFrom<SimFuncOp>(getOperation(),
                                                               getCalleeAttr());
  if (!callee || callee.getEntryKind() != EntryKind::Task)
    return emitOpError("callee must name a sibling task entry");
  if (getArguments().getTypes() != callee.getFunctionType().getInputs())
    return emitOpError("argument types must match the task signature");
  if (!callee.getFunctionType().getResults().empty())
    return emitOpError("task entry must not return SSA results");
  return success();
}

Operation::operand_range SimClassVirtualTaskCallOp::getArguments() {
  size_t count =
      getArgumentCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getArgumentCount(), getValues().size());
  return getValues().take_front(count);
}

Operation::operand_range SimClassVirtualTaskCallOp::getContinuationOperands() {
  return getValues().drop_front(getArguments().size());
}

MutableOperandRange
SimClassVirtualTaskCallOp::getContinuationOperandsMutable() {
  unsigned count =
      getArgumentCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getArgumentCount(), getValues().size());
  return MutableOperandRange(getOperation(), 1 + count,
                             getValues().size() - count);
}

LogicalResult SimClassVirtualTaskCallOp::verify() {
  auto function = getOperation()->getParentOfType<SimFuncOp>();
  if (!function)
    return emitOpError("must be nested in simulation.func");
  if (function.getEntryKind() == EntryKind::Function ||
      function.getEntryKind() == EntryKind::Observer)
    return emitOpError(function.getEntryKind() == EntryKind::Function
                           ? "is not permitted in a zero-time function entry"
                           : "is not permitted in a zero-time observer entry");
  if (getArgumentCountAttr().getValue().isNegative() ||
      static_cast<uint64_t>(getArgumentCount()) > getValues().size())
    return emitOpError("argument count exceeds the value inventory");
  if (getSignatureId() == 0)
    return emitOpError("requires a nonzero signature ID");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}

LogicalResult SimClassVirtualTaskCallOp::verifySymbolUses(
    SymbolTableCollection &symbolTable) {
  if (failed(verifyVPICallSite(*this, symbolTable, true)))
    return failure();
  auto method = symbolTable.lookupNearestSymbolFrom<SimClassMethodDeclOp>(
      getOperation(), getMethodAttr());
  if (!method || !method.getIsVirtual() || !method.getIsTask() ||
      !method.getSlotAttr() || *method.getSlot() != getSlot() ||
      !method.getSignatureIdAttr() ||
      *method.getSignatureId() != getSignatureId())
    return emitOpError("method must name a compatible virtual task slot");
  auto type = cast<FunctionType>(method.getFunctionType());
  SmallVector<Type> inputs{getReceiver().getType()};
  llvm::append_range(inputs, getArguments().getTypes());
  if (type.getNumInputs() != inputs.size() + 1 ||
      !llvm::equal(type.getInputs().drop_front(), inputs) ||
      !type.getResults().empty())
    return emitOpError("receiver or arguments do not match the virtual task");
  return success();
}

LogicalResult SimDPICallOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if (auto adapter = dpi::get<dpi::WordAdapter>(*this)) {
    // Native adapters live in the enclosing module, outside the SV design
    // symbol table. Conversion recreates this link from the import signature.
    auto module = (*this)->getParentOfType<ModuleOp>();
    auto target = module ? dyn_cast_or_null<LLVM::LLVMFuncOp>(
                               symbols.lookupSymbolIn(module, adapter))
                         : LLVM::LLVMFuncOp{};
    if (!target)
      return emitOpError("word adapter ") << adapter
                                          << " must reference an LLVM function";
    auto ptr = LLVM::LLVMPointerType::get(getContext());
    auto type = LLVM::LLVMFunctionType::get(IntegerType::get(getContext(), 32),
                                            {ptr, ptr, ptr, ptr});
    if (target.getFunctionType() != type || target.getCConv() != LLVM::CConv::C)
      return emitOpError(
          "requires an LLVM word adapter of type i32(ptr, ptr, ptr, ptr)");
    if (getIsContext() || getIsTask() ||
        !dpi::isWordSignature(getAbiSignature()) ||
        dpi::get<dpi::ABISignature>(target) != getAbiSignature() ||
        dpi::get<dpi::CIdentifier>(target) != getCIdentifierAttr() ||
        dpi::get<dpi::LogicalInputs>(target) !=
            IntegerAttr::get(
                IntegerType::get(getContext(), 32),
                getLogicalInputs().value_or(getArguments().size())))
      return emitOpError("word adapter does not match the import signature");
  }
  return verifyVPICallSite(*this, symbols, getIsTask());
}

void SimDPICallOp::getEffects(
    SmallVectorImpl<MemoryEffects::EffectInstance> &effects) {
  if (getIsPure())
    return;
  effects.emplace_back(MemoryEffects::Read::get(), ExternalResource::get());
  effects.emplace_back(MemoryEffects::Write::get(), ExternalResource::get());
  effects.emplace_back(MemoryEffects::Read::get(), SchedulerResource::get());
}

LogicalResult SimDPICallOp::verify() {
  if (!getOperation()->getParentOfType<SimFuncOp>())
    return emitOpError("must be nested in simulation.func");
  if (getImportId() == 0)
    return emitOpError("import ID must be nonzero");
  if (getCIdentifier().empty())
    return emitOpError("C identifier must not be empty");
  if (getIsPure() && (getIsContext() || getIsTask()))
    return emitOpError("pure DPI imports cannot be context imports or tasks");
  if (getNumResults() == 0 ||
      !isa<runtime::StatusType>(getResults().back().getType()))
    return emitOpError("must return a trailing runtime status");
  uint64_t logicalInputs = getLogicalInputs().value_or(getArguments().size());
  if (logicalInputs > getAbiSignature().size())
    return emitOpError("logical operand count exceeds the ABI signature");

  SmallVector<dpi::ABIAttr> signature;
  signature.reserve(getAbiSignature().size());
  for (Attribute attr : getAbiSignature()) {
    auto abi = dyn_cast<dpi::ABIAttr>(attr);
    if (!abi)
      return emitOpError("ABI signature entries must be DPI ABI attributes");
    signature.push_back(abi);
  }
  if (schedule::has<schedule::Field::EvalInlineWordImport>(*this) &&
      (getIsContext() || getIsTask() || !dpi::isWordSignature(getAbiSignature())))
    return emitOpError("inline word import requires a non-context function "
                       "with a word signature");
  ArrayAttr openLayouts = getOpenArrayLayoutsAttr();
  if (openLayouts && openLayouts.size() != signature.size())
    return emitOpError(
        "DPI open-array layout inventory must match the ABI signature");
  ArrayAttr aggregateLayouts = getAggregateLayoutsAttr();
  if (aggregateLayouts && aggregateLayouts.size() != signature.size())
    return emitOpError(
        "DPI aggregate layout inventory must match the ABI signature");
  for (auto [index, abi] : llvm::enumerate(signature)) {
    Attribute layout = openLayouts ? openLayouts[index] : Attribute{};
    if (abi.getKind() == dpi::ABIKind::OpenArray) {
      auto open = dyn_cast_or_null<dpi::OpenArrayABIAttr>(layout);
      if (!open)
        return emitOpError("open-array ABI entry has no concrete shape");
      if (abi.getWidth() != open.getElementWidth() ||
          abi.getFourState() != open.getFourState())
        return emitOpError(
            "open-array ABI entry disagrees with its element layout");
    } else if (layout && !isa<UnitAttr>(layout)) {
      return emitOpError("non-open DPI ABI entry has open-array shape");
    }
    Attribute aggregate =
        aggregateLayouts ? aggregateLayouts[index] : Attribute{};
    if (abi.getKind() == dpi::ABIKind::UnpackedAggregate) {
      if (!isa_and_nonnull<dpi::AggregateABIAttr>(aggregate))
        return emitOpError("aggregate ABI entry has no exact C layout");
    } else if (aggregate && !isa<UnitAttr>(aggregate)) {
      return emitOpError("non-aggregate DPI ABI entry has aggregate layout");
    }
  }

  uint64_t outputCursor = logicalInputs;
  if (!getIsTask() && outputCursor < signature.size() &&
      signature[outputCursor].getDirection() == dpi::ArgumentDirection::Result)
    ++outputCursor;
  for (uint64_t index = 0; index != logicalInputs; ++index) {
    dpi::ABIAttr input = signature[index];
    if (input.getDirection() == dpi::ArgumentDirection::Result)
      return emitOpError("a DPI formal cannot have result direction");
    if (input.getDirection() == dpi::ArgumentDirection::Input)
      continue;
    if (outputCursor >= signature.size())
      return emitOpError("DPI signature is missing a formal copy-out");
    dpi::ABIAttr output = signature[outputCursor];
    if (output.getDirection() != dpi::ArgumentDirection::Output ||
        output.getKind() != input.getKind() ||
        output.getWidth() != input.getWidth() ||
        output.getFourState() != input.getFourState() ||
        output.getIsSigned() != input.getIsSigned())
      return emitOpError("DPI formal copy-out must match its input ABI entry");
    if ((openLayouts && openLayouts[index] != openLayouts[outputCursor]) ||
        (aggregateLayouts &&
         aggregateLayouts[index] != aggregateLayouts[outputCursor]))
      return emitOpError("DPI formal copy-out must use its input layout");
    ++outputCursor;
  }
  if (!getIsTask() &&
      llvm::any_of(ArrayRef<dpi::ABIAttr>(signature).drop_front(outputCursor),
                   [](dpi::ABIAttr abi) {
                     return abi.getDirection() ==
                            dpi::ArgumentDirection::Result;
                   }))
    return emitOpError("a DPI function signature must place its result first");
  if (outputCursor != signature.size())
    return emitOpError("DPI signature has excess result entries");

  auto verifyLogicalType = [&](Type type, dpi::ABIAttr abi,
                               uint64_t index) -> LogicalResult {
    if (abi.getKind() == dpi::ABIKind::OpenArray) {
      auto layout = cast<dpi::OpenArrayABIAttr>(openLayouts[index]);
      if (layout.getStorage() == 1)
        return isa<DynamicArrayType, QueueType>(type)
                   ? success()
                   : emitOpError(
                         "dynamic open-array ABI entry requires a dynamic "
                         "array or queue value");
      std::optional<uint64_t> provenance = getProvenanceSpan(type);
      std::optional<unsigned> packed = getPackedWidth(type);
      uint64_t width = layout.getStorage() == 2 ? provenance.value_or(0)
                                                : packed.value_or(0);
      bool fourState = layout.getStorage() == 2
                           ? containsFourStateLeaf(type)
                           : isa<LogicType>(getPackedScalarType(type));
      return width == layout.getTransportWidth() &&
                     fourState == layout.getTransportFourState()
                 ? success()
                 : emitOpError(
                       "fixed open-array value disagrees with its transport "
                       "layout");
    }
    if (abi.getKind() == dpi::ABIKind::UnpackedAggregate) {
      std::optional<uint64_t> width = getProvenanceSpan(type);
      std::function<bool(Type)> hasLogic = [&](Type current) {
        if (Type scalar = getPackedScalarType(current))
          return isa<LogicType>(scalar);
        for (unsigned index = 0, count = getAggregateNumElements(current);
             index != count; ++index)
          if (hasLogic(getAggregateElementType(current, index)))
            return true;
        return false;
      };
      bool fourState = hasLogic(type);
      return isa<UnpackedArrayType, UnpackedStructType>(type) && width &&
                     *width == abi.getWidth() && fourState == abi.getFourState()
                 ? success()
                 : emitOpError(
                       "sized aggregate value disagrees with its DPI layout");
    }
    if (abi.getKind() == dpi::ABIKind::String)
      return isa<StringType>(type)
                 ? success()
                 : emitOpError("string DPI ABI entry requires a string value");
    if (abi.getKind() == dpi::ABIKind::Chandle)
      return isa<ChandleType>(type)
                 ? success()
                 : emitOpError(
                       "chandle DPI ABI entry requires a chandle value");
    if (abi.getKind() == dpi::ABIKind::ShortReal)
      return type.isF32()
                 ? success()
                 : emitOpError("shortreal DPI ABI entry requires an f32 value");
    if (abi.getKind() == dpi::ABIKind::Real)
      return type.isF64()
                 ? success()
                 : emitOpError("real DPI ABI entry requires an f64 value");
    std::optional<unsigned> width = getPackedWidth(type);
    bool fourState = isa<LogicType>(getPackedScalarType(type));
    if (!width || *width != abi.getWidth() || fourState != abi.getFourState())
      return emitOpError(
          "logical operand or result type disagrees with its DPI ABI entry");
    return success();
  };
  if (!getLogicalInputs()) {
    if (!isa<runtime::ContextType, ContextType>(getRuntimeContext().getType()))
      return emitOpError(
          "runtime context must have simulation or runtime context type");
    uint64_t logicalOutputs = signature.size() - logicalInputs;
    if (getArguments().size() != logicalInputs ||
        getNumResults() - 1 != logicalOutputs)
      return emitOpError(
          "ABI signature must describe every data operand and result");
    for (auto [index, pair] : llvm::enumerate(llvm::zip_equal(
             getArguments(),
             ArrayRef<dpi::ABIAttr>(signature).take_front(logicalInputs)))) {
      auto [value, abi] = pair;
      if (failed(verifyLogicalType(value.getType(), abi, index)))
        return failure();
    }
    for (auto [offset, pair] : llvm::enumerate(llvm::zip_equal(
             getResults().drop_back(),
             ArrayRef<dpi::ABIAttr>(signature).drop_front(logicalInputs)))) {
      auto [value, abi] = pair;
      if (failed(
              verifyLogicalType(value.getType(), abi, logicalInputs + offset)))
        return failure();
    }
    return success();
  }

  auto verifyPhysicalTypes =
      [&](TypeRange types, ArrayRef<dpi::ABIAttr> entries, uint64_t entryBase,
          StringRef role) -> LogicalResult {
    size_t physical = 0;
    for (auto [offset, abi] : llvm::enumerate(entries)) {
      auto open =
          abi.getKind() == dpi::ABIKind::OpenArray
              ? cast<dpi::OpenArrayABIAttr>(openLayouts[entryBase + offset])
              : dpi::OpenArrayABIAttr{};
      unsigned planes =
          (open ? open.getTransportFourState() : abi.getFourState()) ? 2 : 1;
      if (physical + planes > types.size())
        return emitOpError()
               << "is missing a physical DPI " << role << " plane";
      for (unsigned plane = 0; plane != planes; ++plane) {
        Type type = types[physical++];
        uint64_t width = abi.getWidth();
        if (open)
          width = open.getTransportWidth();
        bool valid = abi.getKind() == dpi::ABIKind::ShortReal ? type.isF32()
                     : abi.getKind() == dpi::ABIKind::Real
                         ? type.isF64()
                         : isa<IntegerType>(type) &&
                               cast<IntegerType>(type).getWidth() == width;
        if (!valid)
          return emitOpError()
                 << "has a malformed physical DPI " << role << " plane";
      }
    }
    if (physical != types.size())
      return emitOpError() << "has excess physical DPI " << role << " planes";
    return success();
  };
  if (failed(verifyPhysicalTypes(
          getArguments().getTypes(),
          ArrayRef<dpi::ABIAttr>(signature).take_front(logicalInputs), 0,
          "input")))
    return failure();
  return verifyPhysicalTypes(
      getResults().drop_back().getTypes(),
      ArrayRef<dpi::ABIAttr>(signature).drop_front(logicalInputs),
      logicalInputs, "result");
}

LogicalResult SimSpawnOp::verify() {
  if (!getOperation()->getParentOfType<SimFuncOp>())
    return emitOpError("must be nested in simulation.func");
  return success();
}

LogicalResult SimSpawnOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  auto callee = symbolTable.lookupNearestSymbolFrom<SimFuncOp>(getOperation(),
                                                               getCalleeAttr());
  if (!callee || callee.getEntryKind() == EntryKind::Function ||
      callee.getEntryKind() == EntryKind::Observer ||
      callee.getEntryKind() == EntryKind::Task ||
      callee.getEntryKind() == EntryKind::RootInitializer)
    return emitOpError("callee must name a sibling process entry");
  if (getOperandTypes() != callee.getFunctionType().getInputs() ||
      !callee.getFunctionType().getResults().empty())
    return emitOpError("operands must match the void callee signature");
  return success();
}

static LogicalResult verifyProcessContext(Operation *operation) {
  if (!operation->getParentOfType<SimFuncOp>())
    return operation->emitOpError("must be nested in simulation.func");
  return success();
}

LogicalResult SimProcessCurrentOp::verify() {
  return verifyProcessContext(getOperation());
}

LogicalResult SimProcessStatusOp::verify() {
  return verifyProcessContext(getOperation());
}

LogicalResult SimProcessEventPendingOp::verify() {
  return verifyProcessContext(getOperation());
}

LogicalResult SimProcessRandomStateOp::verify() {
  return verifyProcessContext(getOperation());
}

LogicalResult SimProcessSetRandomStateOp::verify() {
  return verifyProcessContext(getOperation());
}

LogicalResult SimControlEnterOp::verify() {
  return verifyPositive(*this, getTargetIdAttr(), "control target ID");
}

SuccessorOperands SimControlBoundaryOp::getSuccessorOperands(unsigned index) {
  assert(index < 2 && "control boundary has two successors");
  return index == 0 ? SuccessorOperands(getResumeOperandsMutable())
                    : SuccessorOperands(MutableOperandRange(
                          getOperation(), getNumOperands(), 0));
}

LogicalResult SimControlBoundaryOp::verify() {
  auto function = getOperation()->getParentOfType<SimFuncOp>();
  if (!function)
    return emitOpError("must be nested in simulation.func");
  if (function.getEntryKind() == EntryKind::Function ||
      function.getEntryKind() == EntryKind::Observer)
    return emitOpError("requires a suspendable process entry");
  if (getResume() == getBody())
    return emitOpError("resume and body successors must be distinct");
  if (getResume()->getParent() != &function.getBody() ||
      getBody()->getParent() != &function.getBody())
    return emitOpError("successors must be blocks in the same function");
  if (getResume() == &function.getBody().front() ||
      getBody() == &function.getBody().front())
    return emitOpError("successors must not target the entry block");
  if (getResumeOperands().getTypes() != getResume()->getArgumentTypes())
    return emitOpError(
        "resume operand types must match resume block arguments");
  if (!getBody()->getArguments().empty())
    return emitOpError("body successor must not have block arguments");
  return success();
}

LogicalResult SimControlDisableOp::verify() {
  if (failed(verifyPositive(*this, getTargetIdAttr(), "control target ID")))
    return failure();
  if (getActivation() &&
      getActivation().getType() != ControlType::get(getContext()))
    return emitOpError("activation must be a control token");
  if (getActivation() && getHierarchical())
    return emitOpError(
        "hierarchical disable must not name one activation token");
  return success();
}

LogicalResult SimControlDisableSelectedOp::verify() {
  if (failed(verifyPositive(*this, getTargetIdAttr(), "control target ID")))
    return failure();
  if (getActivation() && getHierarchical())
    return emitOpError(
        "hierarchical disable must not name one activation token");
  return success();
}

SuccessorOperands
SimControlLocalBoundaryOp::getSuccessorOperands(unsigned index) {
  assert(index < 2);
  return SuccessorOperands(
      MutableOperandRange(getOperation(), getOperation()->getNumOperands(), 0));
}

LogicalResult SimControlLocalBoundaryOp::verify() {
  auto function = getOperation()->getParentOfType<SimFuncOp>();
  if (!function || function.getEntryKind() != EntryKind::Function)
    return emitOpError("requires a synchronous function entry");
  if (getExit() == getBody() || getExit()->getParent() != &function.getBody() ||
      getBody()->getParent() != &function.getBody() ||
      getExit() == &function.getBody().front() ||
      getBody() == &function.getBody().front() ||
      !getExit()->getArguments().empty() || !getBody()->getArguments().empty())
    return emitOpError(
        "requires distinct argument-free local exit and body blocks");
  return success();
}

LogicalResult SimStaticOnceOp::verify() {
  return verifyPositive(*this, getIdAttr(), "static initialization ID");
}

LogicalResult SimDeferredOnceOp::verify() {
  return verifyPositive(*this, getIdAttr(), "deferred assertion site ID");
}

LogicalResult SimSampledReadOp::verify() {
  Type element;
  if (auto ref = dyn_cast<RefType>(getSource().getType()))
    element = ref.getElementType();
  else if (auto net = dyn_cast<NetType>(getSource().getType()))
    element = net.getElementType();
  else
    return emitOpError("source must be a storage or net reference");
  // IEEE 1800-2023 16.5.1 samples real variables too; their storage is the
  // IEEE 754 bit pattern.
  if (element != getResult().getType() || !getSampledValueWidth(element))
    return emitOpError(
        "source element and result must have the same sampleable value type");
  return success();
}

LogicalResult SimSampledHistoryOp::verify() {
  if (getCurrent().getType() != getResult().getType() ||
      !getPackedWidth(getCurrent().getType()))
    return emitOpError("current and result must have one packed type");
  if (failed(verifyPositive(*this, getIdAttr(), "sample history site ID")) ||
      failed(verifyPositive(*this, getDepthAttr(), "sample history depth")))
    return failure();
  return success();
}

LogicalResult SimClockedSampleUpdateOp::verify() {
  if (!getPackedWidth(getCurrent().getType()) &&
      !isManagedHistoryType(getCurrent().getType()))
    return emitOpError("expected a packed value, string, queue or dynamic or "
                       "associative array");
  if (failed(verifyPositive(*this, getIdAttr(), "clocked sample site ID")) ||
      failed(verifyPositive(*this, getDepthAttr(),
                            "clocked sample history depth")))
    return failure();
  return success();
}

LogicalResult SimClockedSampleReadOp::verify() {
  if (!getPackedWidth(getResult().getType()) &&
      !isManagedHistoryType(getResult().getType()))
    return emitOpError("expected a packed value, string, queue or dynamic or "
                       "associative array");
  if (failed(verifyPositive(*this, getIdAttr(), "clocked sample site ID")) ||
      failed(verifyPositive(*this, getDepthAttr(),
                            "clocked sample history depth")))
    return failure();
  if (getAge() > getDepth())
    return emitOpError("sample age must not exceed history depth");
  if (getStrictlyPrior() && getAge() == getDepth())
    return emitOpError(
        "strictly prior sample age must be less than history depth");
  return success();
}

LogicalResult SimStochasticQueueOp::verify() {
  if (getUnitScale() == 0)
    return emitOpError("unit_scale must be positive");
  if (cast<LogicType>(getId().getType()).getWidth() != 32)
    return emitOpError("id must be !simulation.logic<32>");
  if (cast<LogicType>(getFirst().getType()).getWidth() != 32)
    return emitOpError("first must be !simulation.logic<32>");
  if (cast<LogicType>(getSecond().getType()).getWidth() != 32)
    return emitOpError("second must be !simulation.logic<32>");
  if (cast<LogicType>(getPrimary().getType()).getWidth() != 64 ||
      cast<LogicType>(getSecondary().getType()).getWidth() != 64)
    return emitOpError("primary and secondary must be !simulation.logic<64>");
  return success();
}

LogicalResult SimDeferredEnqueueOp::verify() {
  if (failed(verifyPositive(*this, getIdAttr(), "deferred assertion site ID")))
    return failure();
  if (auto assertionID =
          sim::get<sim::metadata::AssertionControlTargetId>(getOperation()))
    return verifyPositive(*this, assertionID,
                          "deferred assertion control target ID");
  return success();
}

LogicalResult SimDeferredMatureOp::verify() {
  if (!getTicket().getType().isInteger(64))
    return emitOpError("ticket must be an i64");
  return success();
}

LogicalResult SimAssertionControlOp::verify() {
  return verifyPositive(*this, getAssertionIdAttr(),
                        "assertion control target ID");
}

LogicalResult SimAssertionControlDynamicOp::verify() {
  return verifyPositive(*this, getAssertionIdAttr(),
                        "assertion control target ID");
}

LogicalResult SimAssertionEnabledOp::verify() {
  return verifyPositive(*this, getAssertionIdAttr(),
                        "assertion control target ID");
}

LogicalResult SimAssertionActionStateOp::verify() {
  return verifyPositive(*this, getAssertionIdAttr(),
                        "assertion control target ID");
}

LogicalResult SimAssertionKillEpochOp::verify() {
  return verifyPositive(*this, getAssertionIdAttr(),
                        "assertion control target ID");
}

LogicalResult SimContextStorageOp::verify() {
  return verifyNonnegative(*this, getIdAttr(), "storage ID");
}
LogicalResult SimContextNetOp::verify() {
  return verifyNonnegative(*this, getIdAttr(), "net ID");
}
LogicalResult SimContextDriverOp::verify() {
  return verifyNonnegative(*this, getIdAttr(), "driver ID");
}
LogicalResult SimContextEventOp::verify() {
  return verifyNonnegative(*this, getIdAttr(), "event ID");
}

static bool isUnionAggregate(Type type) {
  return isa<PackedUnionType, UnpackedUnionType>(type);
}

static bool isStructOrArrayAggregate(Type type) {
  return isAggregateType(type) && !isUnionAggregate(type);
}

LogicalResult SimPackedFlattenOp::verify() {
  if (!isAggregateType(getInput().getType()) ||
      !getPackedScalarType(getInput().getType()))
    return emitOpError("input must be a packed aggregate");
  if (getResult().getType() != getPackedScalarType(getInput().getType()))
    return emitOpError(
        "result must be the aggregate's width- and state-matched scalar");
  return success();
}

LogicalResult SimPackedUnflattenOp::verify() {
  if (!isAggregateType(getResult().getType()) ||
      !getPackedScalarType(getResult().getType()))
    return emitOpError("result must be a packed aggregate");
  if (getInput().getType() != getPackedScalarType(getResult().getType()))
    return emitOpError(
        "input must be the aggregate's width- and state-matched scalar");
  return success();
}

static LogicalResult verifyAggregateIndex(Operation *operation, Type aggregate,
                                          IntegerAttr index, Type result,
                                          bool requireUnion) {
  if (!isAggregateType(aggregate) ||
      requireUnion != isUnionAggregate(aggregate))
    return operation->emitOpError()
           << (requireUnion ? "input must be a union"
                            : "input must be a struct or fixed array");
  if (index.getValue().isNegative() || index.getValue().getActiveBits() > 32)
    return operation->emitOpError("aggregate index must be nonnegative");
  uint64_t ordinal = index.getValue().getZExtValue();
  Type expected = ordinal <= std::numeric_limits<unsigned>::max()
                      ? getAggregateElementType(aggregate, ordinal)
                      : Type{};
  if (!expected)
    return operation->emitOpError("aggregate index is out of range");
  if (result != expected)
    return operation->emitOpError()
           << "result type must match aggregate element type " << expected;
  return success();
}

LogicalResult SimAggregateDefaultOp::verify() {
  if (!isAggregateType(getResult().getType()))
    return emitOpError("result must be a fixed aggregate type");
  return success();
}

LogicalResult SimAggregateCreateEventsOp::verify() {
  if (!isa<UnpackedArrayType, UnpackedStructType, UnpackedUnionType>(
          getResult().getType()))
    return emitOpError("result must be an unpacked array, struct or union");
  return success();
}

LogicalResult SimAggregateCreateStringsOp::verify() {
  if (!isa<UnpackedArrayType, UnpackedStructType, UnpackedUnionType>(
          getResult().getType()))
    return emitOpError("result must be an unpacked array, struct or union");
  return success();
}

LogicalResult SimAggregateConstructOp::verify() {
  Type type = getResult().getType();
  if (!isStructOrArrayAggregate(type))
    return emitOpError("result must be a struct or fixed array");
  if (getElements().size() != getAggregateNumElements(type))
    return emitOpError("requires one operand per aggregate element");
  for (auto [index, element] : llvm::enumerate(getElements()))
    if (element.getType() != getAggregateElementType(type, index))
      return emitOpError() << "operand #" << index
                           << " does not match its aggregate element type";
  return success();
}

LogicalResult SimAggregateSplatOp::verify() {
  Type type = getResult().getType();
  if (!isa<PackedArrayType, UnpackedArrayType>(type))
    return emitOpError("result must be a fixed array");
  if (getAggregateNumElements(type) == 0)
    return emitOpError("result array must not be empty");
  Type element = getAggregateElementType(type, 0);
  if (getInput().getType() != element) {
    auto group = dyn_cast<UnpackedArrayType>(getInput().getType());
    if (!isa<UnpackedArrayType>(type) || !group ||
        group.getElementType() != element ||
        getAggregateNumElements(group) < 2 ||
        getAggregateNumElements(type) % getAggregateNumElements(group) != 0 ||
        getArrayElementStorageStride(type) !=
            getArrayElementStorageStride(group))
      return emitOpError(
          "input must match the element or a whole repeating group");
  }
  SmallVector<ManagedHandleSlot> managedSlots;
  if (!getManagedHandleSlots(element, managedSlots))
    return emitOpError("array element has no fixed storage layout");
  if (!managedSlots.empty())
    return emitOpError("managed array elements cannot be splatted");
  if (isa<FloatType>(getInput().getType()))
    return emitOpError("floating-point array elements cannot be splatted");
  return success();
}

LogicalResult SimArrayCompareOp::verify() {
  CompareKind kind = getKind();
  if (kind != CompareKind::CaseEq && kind != CompareKind::Eq)
    return emitOpError("only case_eq and eq array comparisons are supported");
  auto layout = getArrayCompareLayout(getLhs().getType(), getRhs().getType());
  if (!layout)
    return emitOpError("operands must be fixed unpacked arrays of plain "
                       "integral elements with matching flat storage layout");
  Type resultType = getResult().getType();
  if (kind == CompareKind::CaseEq) {
    if (!resultType.isInteger(1))
      return emitOpError("case_eq array comparison must return i1");
    return success();
  }
  auto logic = dyn_cast<LogicType>(resultType);
  if (!resultType.isInteger(1) && (!logic || logic.getWidth() != 1))
    return emitOpError(
        "eq array comparison must return i1 or !simulation.logic<1>");
  return success();
}

OpFoldResult SimArrayCompareOp::fold(FoldAdaptor) {
  if (getLhs() != getRhs())
    return {};
  Type resultType = getResult().getType();
  if (!resultType.isInteger(1))
    return {};
  auto layout = getArrayCompareLayout(getLhs().getType(), getRhs().getType());
  if (!layout)
    return {};
  if (getKind() == CompareKind::CaseEq || !layout->fourState)
    return BoolAttr::get(getContext(), true);
  return {};
}

LogicalResult SimAggregateExportBitstreamOp::verify() {
  Type input = getInput().getType();
  Type result = getResult().getType();
  std::optional<SmallVector<uint64_t>> languagePlan =
      getFixedBitStreamPlan(input);
  std::optional<SmallVector<uint64_t>> dpiPlan =
      getDPIAggregateBitStreamPlan(input);
  ArrayRef<int64_t> actual = getPlan();
  auto matches = [&](const std::optional<SmallVector<uint64_t>> &candidate) {
    return candidate && actual.size() == candidate->size() &&
           llvm::equal(actual, *candidate, [](int64_t lhs, uint64_t rhs) {
             return static_cast<uint64_t>(lhs) == rhs;
           });
  };
  const SmallVector<uint64_t> *expected = matches(languagePlan) ? &*languagePlan
                                          : matches(dpiPlan)    ? &*dpiPlan
                                                                : nullptr;
  std::optional<unsigned> resultWidth = getPackedWidth(result);
  if (!languagePlan && !dpiPlan)
    return emitOpError(
        "input must be a nonempty fixed unpacked array or struct of fixed "
        "packed leaves");
  if (!expected)
    return emitOpError("plan does not match the fixed aggregate layout");
  if (!isa<IntegerType, LogicType>(result) || !resultWidth ||
      *resultWidth != (*expected)[3])
    return emitOpError(
        "result must be a packed bit or logic value exactly matching the "
        "source bit-stream width");
  return success();
}

LogicalResult SimAggregateImportBitstreamOp::verify() {
  Type input = getInput().getType();
  Type result = getResult().getType();
  std::optional<SmallVector<uint64_t>> languagePlan =
      getFixedBitStreamImportPlan(result);
  std::optional<SmallVector<uint64_t>> dpiPlan =
      getDPIAggregateBitStreamImportPlan(result);
  ArrayRef<int64_t> actual = getPlan();
  auto matches = [&](const std::optional<SmallVector<uint64_t>> &candidate) {
    return candidate && actual.size() == candidate->size() &&
           llvm::equal(actual, *candidate, [](int64_t lhs, uint64_t rhs) {
             return static_cast<uint64_t>(lhs) == rhs;
           });
  };
  const SmallVector<uint64_t> *expected = matches(languagePlan) ? &*languagePlan
                                          : matches(dpiPlan)    ? &*dpiPlan
                                                                : nullptr;
  std::optional<unsigned> inputWidth = getPackedWidth(input);
  if (!languagePlan && !dpiPlan)
    return emitOpError(
        "result must be a nonempty fixed unpacked array or struct of fixed "
        "packed leaves");
  if (!expected)
    return emitOpError("plan does not match the fixed aggregate layout");
  if (!isa<IntegerType, LogicType>(input) || !inputWidth ||
      *inputWidth != (*expected)[3])
    return emitOpError(
        "input must be a packed bit or logic value exactly matching the "
        "result bit-stream width");
  return success();
}

LogicalResult SimAggregateExtractOp::verify() {
  return verifyAggregateIndex(*this, getInput().getType(), getIndexAttr(),
                              getResult().getType(), false);
}

LogicalResult SimAggregateInsertOp::verify() {
  if (getInput().getType() != getResult().getType())
    return emitOpError("input and result aggregate types must match");
  if (auto unionType = dyn_cast<UnpackedUnionType>(getInput().getType())) {
    if (unionType.getIsTagged())
      return emitOpError("tagged unions require an active-member update");
    return verifyAggregateIndex(*this, getInput().getType(), getIndexAttr(),
                                getReplacement().getType(), true);
  }
  return verifyAggregateIndex(*this, getInput().getType(), getIndexAttr(),
                              getReplacement().getType(), false);
}

LogicalResult SimArrayDynExtractOp::verify() {
  Type type = getInput().getType();
  if (!isa<PackedArrayType, UnpackedArrayType>(type))
    return emitOpError("input must be a fixed array");
  if (failed(verifyNormalizedIndex(*this, getIndex().getType())))
    return failure();
  if (getResult().getType() != getAggregateElementType(type, 0))
    return emitOpError("result must match the array element type");
  return success();
}

LogicalResult SimArrayDynInsertOp::verify() {
  Type type = getInput().getType();
  if (!isa<PackedArrayType, UnpackedArrayType>(type))
    return emitOpError("input must be a fixed array");
  if (getResult().getType() != type)
    return emitOpError("input and result array types must match");
  if (failed(verifyNormalizedIndex(*this, getIndex().getType())))
    return failure();
  if (getReplacement().getType() != getAggregateElementType(type, 0))
    return emitOpError("replacement must match the array element type");
  return success();
}

LogicalResult SimUnionConstructOp::verify() {
  return verifyAggregateIndex(*this, getResult().getType(), getIndexAttr(),
                              getValue().getType(), true);
}

LogicalResult SimUnionExtractOp::verify() {
  return verifyAggregateIndex(*this, getInput().getType(), getIndexAttr(),
                              getResult().getType(), true);
}

LogicalResult SimUnionIsActiveOp::verify() {
  Type type = getInput().getType();
  bool tagged = false;
  if (auto packed = dyn_cast<PackedUnionType>(type))
    tagged = packed.getIsTagged();
  else if (auto unpacked = dyn_cast<UnpackedUnionType>(type))
    tagged = unpacked.getIsTagged();
  else
    return emitOpError("input must be a tagged union");
  if (!tagged)
    return emitOpError("input union must be tagged");
  if (getIndexAttr().getValue().isNegative() ||
      getIndex() >= getAggregateNumElements(type))
    return emitOpError("tagged union member index is out of range");
  return success();
}

OpFoldResult SimUnionIsActiveOp::fold(FoldAdaptor) {
  if (auto packed = dyn_cast<PackedUnionType>(getInput().getType());
      packed && packed.getTagBits() == 0)
    return IntegerAttr::get(getResult().getType(), true);
  if (auto construct = getInput().getDefiningOp<SimUnionConstructOp>())
    return IntegerAttr::get(getResult().getType(),
                            construct.getIndex() == getIndex());
  return {};
}

static LogicalResult verifySubelementPath(Operation *operation, Type input,
                                          ArrayRef<int64_t> indices,
                                          Type result) {
  if (indices.empty())
    return operation->emitOpError("subelement path must not be empty");
  Type current = input;
  for (int64_t index : indices) {
    if (index < 0 ||
        static_cast<uint64_t>(index) > std::numeric_limits<unsigned>::max())
      return operation->emitOpError("subelement index must be nonnegative");
    current = getAggregateElementType(current, static_cast<unsigned>(index));
    if (!current)
      return operation->emitOpError("subelement path is out of range");
  }
  if (current != result)
    return operation->emitOpError()
           << "result element type must match selected subelement " << current;
  return success();
}

LogicalResult SimRefSubelementOp::verify() {
  return verifySubelementPath(*this, getInput().getType().getElementType(),
                              getIndices(),
                              getResult().getType().getElementType());
}

LogicalResult SimDriverSubelementOp::verify() {
  return verifySubelementPath(*this, getInput().getType().getElementType(),
                              getIndices(),
                              getResult().getType().getElementType());
}

static LogicalResult verifyArrayElementView(Operation *operation, Type input,
                                            Type index, Type result) {
  if (!isa<PackedArrayType, UnpackedArrayType>(input))
    return operation->emitOpError("input element must be a fixed array");
  if (failed(verifyNormalizedIndex(operation, index)))
    return failure();
  if (result != getAggregateElementType(input, 0))
    return operation->emitOpError("result must match the array element type");
  return success();
}

LogicalResult SimRefArrayElementOp::verify() {
  return verifyArrayElementView(*this, getInput().getType().getElementType(),
                                getIndex().getType(),
                                getResult().getType().getElementType());
}

LogicalResult SimDriverArrayElementOp::verify() {
  return verifyArrayElementView(*this, getInput().getType().getElementType(),
                                getIndex().getType(),
                                getResult().getType().getElementType());
}

LogicalResult SimRefAllocOp::verify() {
  if (getInitialValue().getType() != getResult().getType().getElementType())
    return emitOpError("initial value must match allocated element type");
  return success();
}

/// Whether the allocation's block lies on a cycle: some predecessor of it is
/// reachable from it, which one search from its successors for the block
/// itself decides.
static bool isReenteredAllocation(SimRefAllocOp allocation) {
  Block *block = allocation->getBlock();
  if (block->hasNoPredecessors())
    return false;
  SmallVector<Block *> worklist(block->getSuccessors());
  SmallPtrSet<Block *, 16> visited;
  while (!worklist.empty()) {
    Block *next = worklist.pop_back_val();
    if (next == block)
      return true;
    if (visited.insert(next).second)
      llvm::append_range(worklist, next->getSuccessors());
  }
  return false;
}

static bool isResetBeforeFirstUse(SimRefAllocOp allocation) {
  Value reference = allocation.getResult();
  for (Operation *operation = allocation->getNextNode(); operation;
       operation = operation->getNextNode()) {
    bool usesReference =
        llvm::any_of(reference.getUsers(), [&](Operation *user) {
          return user == operation || operation->isProperAncestor(user);
        });
    if (!usesReference)
      continue;
    auto store = dyn_cast<SimRefStoreOp>(operation);
    return store && store.getReference() == reference;
  }
  return false;
}

bool needsReentryReset(SimRefAllocOp allocation) {
  return isReenteredAllocation(allocation) &&
         !isResetBeforeFirstUse(allocation);
}

// A disabled named block resumes after the block from the suspension it was
// waiting at (IEEE 1800-2023 9.6.2), with the values its variables have then.
// Generic mem2reg models the boundary's resume edge as leaving the boundary
// itself and would forward the value the slot had when the block was entered.
// A slot declared outside such a block and written inside it, when the block
// can suspend, therefore stays in memory.
static bool isWrittenAcrossControlResume(SimRefAllocOp allocation,
                                         DominanceInfo *cachedDominance) {
  Region *region = allocation->getParentRegion();
  SmallVector<SimControlBoundaryOp> boundaries;
  for (Block &block : *region)
    if (auto boundary = dyn_cast<SimControlBoundaryOp>(block.getTerminator()))
      boundaries.push_back(boundary);
  if (boundaries.empty())
    return false;
  std::optional<DominanceInfo> ownedDominance;
  if (!cachedDominance)
    ownedDominance.emplace(region->getParentOp());
  DominanceInfo &dominance =
      cachedDominance ? *cachedDominance : *ownedDominance;
  for (SimControlBoundaryOp boundary : boundaries) {
    Block *body = boundary.getBody();
    if (dominance.dominates(body, allocation->getBlock()))
      continue;
    bool suspends = llvm::any_of(*region, [&](Block &block) {
      Operation *terminator = block.getTerminator();
      return dominance.dominates(body, &block) && isSuspensionOp(terminator) &&
             !isa<SimControlBoundaryOp>(terminator);
    });
    if (!suspends)
      continue;
    SmallVector<Value> references{allocation.getResult()};
    while (!references.empty()) {
      Value reference = references.pop_back_val();
      for (Operation *user : reference.getUsers()) {
        if (auto load = dyn_cast<SimRefLoadOp>(user);
            load && load.getReference() == reference)
          continue;
        Operation *ancestor = region->findAncestorOpInRegion(*user);
        if (ancestor && dominance.dominates(body, ancestor->getBlock()))
          return true;
        for (Value result : user->getResults())
          if (isa<RefType>(result.getType()))
            references.push_back(result);
      }
    }
  }
  return false;
}

bool isPromotableLocalSlot(SimRefAllocOp allocation, DominanceInfo *dominance) {
  // The initial value belongs to each execution of ref.alloc, not merely to
  // the first entry into its function. Generic mem2reg models an allocator as
  // one definition. A cyclic allocation is therefore only safe to promote
  // when an explicit store resets it before its first use on every reentry.
  if (needsReentryReset(allocation))
    return false;
  return !isWrittenAcrossControlResume(allocation, dominance);
}

SmallVector<MemorySlot> SimRefAllocOp::getPromotableSlots() {
  if (!isPromotableLocalSlot(*this))
    return {};
  return {{getResult(), getResult().getType().getElementType()}};
}

static std::optional<unsigned> getUnionSelectedInitializer(Value value) {
  if (auto construct = value.getDefiningOp<SimUnionConstructOp>())
    return static_cast<unsigned>(construct.getIndex());
  if (auto defaultValue = value.getDefiningOp<SimAggregateDefaultOp>()) {
    Type type = defaultValue.getResult().getType();
    if (auto packed = dyn_cast<PackedUnionType>(type);
        packed && packed.getIsTagged() && !containsFourStateLeaf(type))
      return 0;
    if (auto unpacked = dyn_cast<UnpackedUnionType>(type);
        unpacked && !unpacked.getIsTagged())
      return 0;
  }
  return std::nullopt;
}

SmallVector<DestructurableMemorySlot> SimRefAllocOp::getDestructurableSlots() {
  if (needsReentryReset(*this))
    return {};
  Type elementType = getResult().getType().getElementType();
  auto destructurable = dyn_cast<DestructurableTypeInterface>(elementType);
  if (!destructurable)
    return {};
  std::optional<DenseMap<Attribute, Type>> elements =
      destructurable.getSubelementIndexMap();
  if (!elements || elements->empty())
    return {};

  // A union can only lose its shared backing when every view and its
  // initializer agree on one active field. Whole accesses and mixed views
  // deliberately retain the allocation.
  if (isUnionAggregate(elementType)) {
    std::optional<unsigned> selected =
        getUnionSelectedInitializer(getInitialValue());
    if (!selected)
      return {};
    for (OpOperand &use : getResult().getUses()) {
      auto view = dyn_cast<SimRefSubelementOp>(use.getOwner());
      if (!view || use.get() != view.getInput() || view.getIndices().empty() ||
          static_cast<unsigned>(view.getIndices()[0]) != *selected)
        return {};
    }
  }
  return {DestructurableMemorySlot{{getResult(), elementType}, *elements}};
}

bool containsSequentialContainer(Type type) {
  if (isa<DynamicArrayType, QueueType, AssocArrayType>(type))
    return true;
  if (auto array = dyn_cast<UnpackedArrayType>(type))
    return containsSequentialContainer(array.getElementType());
  auto choice = dyn_cast<UnpackedUnionType>(type);
  if (isa<UnpackedStructType>(type) || (choice && choice.getIsTagged()))
    for (unsigned index = 0, count = getAggregateNumElements(type);
         index != count; ++index)
      if (containsSequentialContainer(getAggregateElementType(type, index)))
        return true;
  return false;
}

Value cloneSequentialValue(OpBuilder &builder, Location location, Value value) {
  return copyAssignedValue(builder, location, value, {}, false);
}

Value copyAssignedValue(OpBuilder &builder, Location location, Value value,
                        Value current, bool owned) {
  Type type = value.getType();
  if (isa<DynamicArrayType, QueueType, AssocArrayType>(type))
    return SimContainerCloneOp::create(builder, location, type, value, current,
                                       owned);
  if (!containsSequentialContainer(type))
    return value;

  auto copyElement = [&](Value element, unsigned index) {
    Value previous;
    if (current && containsSequentialContainer(element.getType())) {
      if (isa<UnpackedUnionType>(type))
        previous = SimUnionExtractOp::create(builder, location,
                                             element.getType(), current, index);
      else
        previous = SimAggregateExtractOp::create(
            builder, location, element.getType(), current, index);
    }
    return copyAssignedValue(builder, location, element, previous, owned);
  };

  // A tagged value copies its active member by value (7.3.2, 7.6, 11.9).
  // The disjoint slots of inactive alternatives hold null handles. Keep
  // the original bits for a scalar alternative or an uninitialized tag.
  if (isa<UnpackedUnionType>(type)) {
    if (auto construct = value.getDefiningOp<SimUnionConstructOp>()) {
      Value copy = copyElement(construct.getValue(), construct.getIndex());
      return SimUnionConstructOp::create(builder, location, type, copy,
                                         construct.getIndex());
    }
    Value result = value;
    for (unsigned i = 0, n = getAggregateNumElements(type); i < n; ++i) {
      Type member = getAggregateElementType(type, i);
      if (!containsSequentialContainer(member))
        continue;
      Value active = SimUnionIsActiveOp::create(builder, location,
                                                builder.getI1Type(), value, i);
      Value slot =
          SimUnionExtractOp::create(builder, location, member, value, i);
      Value copy = copyElement(slot, i);
      Value tagged =
          SimUnionConstructOp::create(builder, location, type, copy, i);
      result =
          arith::SelectOp::create(builder, location, active, tagged, result);
    }
    return result;
  }

  SmallVector<Value> elements;
  unsigned count = getAggregateNumElements(type);
  elements.reserve(count);
  for (unsigned index = 0; index < count; ++index) {
    Type elementType = getAggregateElementType(type, index);
    Value element = SimAggregateExtractOp::create(builder, location,
                                                  elementType, value, index);
    elements.push_back(copyElement(element, index));
  }
  return SimAggregateConstructOp::create(builder, location, type, elements);
}

Value materializeDefaultValue(OpBuilder &builder, Location location,
                              Type type) {
  if (isAggregateType(type))
    return SimAggregateDefaultOp::create(builder, location, type);
  if (auto integer = dyn_cast<IntegerType>(type))
    return arith::ConstantOp::create(builder, location, integer,
                                     builder.getIntegerAttr(integer, 0));
  if (isa<FloatType>(type))
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getFloatAttr(type, 0.0));
  if (auto logic = dyn_cast<LogicType>(type)) {
    auto plane = IntegerType::get(type.getContext(), logic.getWidth());
    return SimLogicConstantOp::create(
        builder, location, logic,
        builder.getIntegerAttr(plane, APInt::getZero(logic.getWidth())),
        builder.getIntegerAttr(plane, APInt::getAllOnes(logic.getWidth())));
  }
  if (isa<TimeType>(type))
    return SimTimeConstantOp::create(builder, location, type,
                                     builder.getI64IntegerAttr(0));
  // IEEE 1800-2023 6.8 Table 6-7: a class handle, chandle or virtual
  // interface is null and a string empty; 7.5, 7.8, 7.10: a dynamic array,
  // associative array or queue starts empty. The null managed handle is the
  // empty string or container. An event defaults to a new event instead.
  if (isa<ClassHandleType>(type))
    return SimClassNullOp::create(builder, location, type);
  if (isa<ChandleType>(type))
    return SimChandleNullOp::create(builder, location);
  if (isa<VirtualInterfaceType>(type))
    return SimVirtualInterfaceNullOp::create(builder, location, type);
  if (isa<StringType, DynamicArrayType, QueueType, AssocArrayType, MailboxType,
          SemaphoreType>(type))
    return SimManagedNullOp::create(builder, location, type);
  return {};
}

DenseMap<Attribute, MemorySlot> SimRefAllocOp::destructure(
    const DestructurableMemorySlot &slot,
    const llvm::SmallPtrSetImpl<Attribute> &usedIndices, OpBuilder &builder,
    SmallVectorImpl<DestructurableAllocationOpInterface> &newAllocators) {
  assert(slot.ptr == getResult());
  builder.setInsertionPointAfter(*this);
  SmallVector<Attribute> sorted(usedIndices.begin(), usedIndices.end());
  llvm::sort(sorted, [](Attribute lhs, Attribute rhs) {
    return cast<IntegerAttr>(lhs).getInt() < cast<IntegerAttr>(rhs).getInt();
  });

  DenseMap<Attribute, MemorySlot> subslots;
  for (Attribute attribute : sorted) {
    unsigned index = cast<IntegerAttr>(attribute).getInt();
    Type type = slot.subelementTypes.lookup(attribute);
    Value initial;
    if (auto construct =
            getInitialValue().getDefiningOp<SimAggregateConstructOp>())
      initial = construct.getElements()[index];
    else if (auto construct =
                 getInitialValue().getDefiningOp<SimUnionConstructOp>();
             construct && construct.getIndex() == index)
      initial = construct.getValue();
    else if (isUnionAggregate(slot.elemType))
      initial = SimUnionExtractOp::create(builder, getLoc(), type,
                                          getInitialValue(), index);
    else
      initial = SimAggregateExtractOp::create(builder, getLoc(), type,
                                              getInitialValue(), index);
    auto allocation = SimRefAllocOp::create(
        builder, getLoc(), RefType::get(getContext(), type), initial);
    newAllocators.push_back(allocation);
    subslots.try_emplace(attribute, MemorySlot{allocation.getResult(), type});
  }
  return subslots;
}

std::optional<DestructurableAllocationOpInterface>
SimRefAllocOp::handleDestructuringComplete(const DestructurableMemorySlot &slot,
                                           OpBuilder &) {
  assert(slot.ptr == getResult());
  getOperation()->erase();
  return std::nullopt;
}

Value SimRefAllocOp::getDefaultValue(const MemorySlot &, OpBuilder &) {
  return getInitialValue();
}

void SimRefAllocOp::handleBlockArgument(const MemorySlot &, BlockArgument,
                                        OpBuilder &) {}

std::optional<PromotableAllocationOpInterface>
SimRefAllocOp::handlePromotionComplete(const MemorySlot &, Value, OpBuilder &) {
  getOperation()->erase();
  return std::nullopt;
}

bool SimRefLoadOp::loadsFrom(const MemorySlot &slot) {
  return getReference() == slot.ptr;
}
bool SimRefLoadOp::storesTo(const MemorySlot &) { return false; }
Value SimRefLoadOp::getStored(const MemorySlot &, OpBuilder &, Value,
                              const DataLayout &) {
  return {};
}
bool SimRefLoadOp::canUsesBeRemoved(
    const MemorySlot &slot,
    const llvm::SmallPtrSetImpl<OpOperand *> &blockingUses,
    SmallVectorImpl<OpOperand *> &, const DataLayout &) {
  return getReference() == slot.ptr &&
         llvm::all_of(blockingUses, [&](OpOperand *use) {
           return use == &getReferenceMutable();
         });
}
DeletionKind SimRefLoadOp::removeBlockingUses(
    const MemorySlot &, const llvm::SmallPtrSetImpl<OpOperand *> &, OpBuilder &,
    Value reachingDefinition, const DataLayout &) {
  getResult().replaceAllUsesWith(reachingDefinition);
  return DeletionKind::Delete;
}

bool SimRefStoreOp::loadsFrom(const MemorySlot &) { return false; }
bool SimRefStoreOp::storesTo(const MemorySlot &slot) {
  return getReference() == slot.ptr;
}
Value SimRefStoreOp::getStored(const MemorySlot &slot, OpBuilder &, Value,
                               const DataLayout &) {
  return storesTo(slot) ? getValue() : Value{};
}
bool SimRefStoreOp::canUsesBeRemoved(
    const MemorySlot &slot,
    const llvm::SmallPtrSetImpl<OpOperand *> &blockingUses,
    SmallVectorImpl<OpOperand *> &, const DataLayout &) {
  return getReference() == slot.ptr &&
         llvm::all_of(blockingUses, [&](OpOperand *use) {
           return use == &getReferenceMutable();
         });
}
DeletionKind
SimRefStoreOp::removeBlockingUses(const MemorySlot &,
                                  const llvm::SmallPtrSetImpl<OpOperand *> &,
                                  OpBuilder &, Value, const DataLayout &) {
  return DeletionKind::Delete;
}

static SmallVector<Attribute>
getSortedSubslotIndices(const DestructurableMemorySlot &slot) {
  SmallVector<Attribute> indices;
  indices.reserve(slot.subelementTypes.size());
  for (auto [index, type] : slot.subelementTypes)
    indices.push_back(index);
  llvm::sort(indices, [](Attribute lhs, Attribute rhs) {
    return cast<IntegerAttr>(lhs).getInt() < cast<IntegerAttr>(rhs).getInt();
  });
  return indices;
}

bool SimRefLoadOp::canRewire(const DestructurableMemorySlot &slot,
                             llvm::SmallPtrSetImpl<Attribute> &usedIndices,
                             SmallVectorImpl<MemorySlot> &,
                             const DataLayout &) {
  if (getReference() != slot.ptr || getResult().getType() != slot.elemType ||
      isUnionAggregate(slot.elemType))
    return false;
  if (isa<PackedArrayType, UnpackedArrayType>(slot.elemType) &&
      llvm::any_of(getResult().getUsers(), [](Operation *user) {
        return isa<SimArrayDynExtractOp, SimArrayDynInsertOp>(user);
      }))
    return false;
  for (Attribute index : getSortedSubslotIndices(slot))
    usedIndices.insert(index);
  return true;
}

DeletionKind SimRefLoadOp::rewire(const DestructurableMemorySlot &slot,
                                  DenseMap<Attribute, MemorySlot> &subslots,
                                  OpBuilder &builder, const DataLayout &) {
  SmallVector<Value> elements;
  for (Attribute index : getSortedSubslotIndices(slot)) {
    MemorySlot subslot = subslots.at(index);
    elements.push_back(
        SimRefLoadOp::create(builder, getLoc(), subslot.elemType, subslot.ptr));
  }
  Value reconstructed = SimAggregateConstructOp::create(
      builder, getLoc(), slot.elemType, elements);
  getResult().replaceAllUsesWith(reconstructed);
  return DeletionKind::Delete;
}

LogicalResult SimRefLoadOp::ensureOnlySafeAccesses(
    const MemorySlot &slot, SmallVectorImpl<MemorySlot> &, const DataLayout &) {
  return success(getReference() != slot.ptr ||
                 getResult().getType() == slot.elemType);
}

bool SimRefStoreOp::canRewire(const DestructurableMemorySlot &slot,
                              llvm::SmallPtrSetImpl<Attribute> &usedIndices,
                              SmallVectorImpl<MemorySlot> &,
                              const DataLayout &) {
  if (getReference() != slot.ptr || getValue() == slot.ptr ||
      getValue().getType() != slot.elemType || isUnionAggregate(slot.elemType))
    return false;
  for (Attribute index : getSortedSubslotIndices(slot))
    usedIndices.insert(index);
  return true;
}

DeletionKind SimRefStoreOp::rewire(const DestructurableMemorySlot &slot,
                                   DenseMap<Attribute, MemorySlot> &subslots,
                                   OpBuilder &builder, const DataLayout &) {
  for (Attribute attribute : getSortedSubslotIndices(slot)) {
    unsigned index = cast<IntegerAttr>(attribute).getInt();
    MemorySlot subslot = subslots.at(attribute);
    Value element = SimAggregateExtractOp::create(
        builder, getLoc(), subslot.elemType, getValue(), index);
    SimRefStoreOp::create(builder, getLoc(), element, subslot.ptr);
  }
  return DeletionKind::Delete;
}

LogicalResult SimRefStoreOp::ensureOnlySafeAccesses(
    const MemorySlot &slot, SmallVectorImpl<MemorySlot> &, const DataLayout &) {
  return success(getReference() != slot.ptr ||
                 getValue().getType() == slot.elemType);
}

static Attribute getFirstSubelementIndex(DenseI64ArrayAttr indices,
                                         MLIRContext *context) {
  if (!indices || indices.empty() || indices[0] < 0 ||
      static_cast<uint64_t>(indices[0]) > std::numeric_limits<uint32_t>::max())
    return {};
  return getSubelementIndexAttr(context, static_cast<unsigned>(indices[0]));
}

bool SimRefSubelementOp::canRewire(
    const DestructurableMemorySlot &slot,
    llvm::SmallPtrSetImpl<Attribute> &usedIndices,
    SmallVectorImpl<MemorySlot> &mustBeSafelyUsed, const DataLayout &) {
  if (getInput() != slot.ptr)
    return false;
  Attribute index = getFirstSubelementIndex(getIndicesAttr(), getContext());
  if (!index || !slot.subelementTypes.contains(index))
    return false;
  usedIndices.insert(index);
  mustBeSafelyUsed.push_back(
      {getResult(), getResult().getType().getElementType()});
  return true;
}

DeletionKind
SimRefSubelementOp::rewire(const DestructurableMemorySlot &,
                           DenseMap<Attribute, MemorySlot> &subslots,
                           OpBuilder &builder, const DataLayout &) {
  Attribute index = getFirstSubelementIndex(getIndicesAttr(), getContext());
  MemorySlot subslot = subslots.at(index);
  Value replacement = subslot.ptr;
  ArrayRef<int64_t> path = getIndices();
  if (path.size() > 1) {
    auto remaining = builder.getDenseI64ArrayAttr(path.drop_front());
    replacement = SimRefSubelementOp::create(
        builder, getLoc(), getResult().getType(), subslot.ptr, remaining);
  }
  getResult().replaceAllUsesWith(replacement);
  return DeletionKind::Delete;
}

LogicalResult SimRefSubelementOp::ensureOnlySafeAccesses(
    const MemorySlot &slot, SmallVectorImpl<MemorySlot> &mustBeSafelyUsed,
    const DataLayout &) {
  if (getInput() != slot.ptr)
    return success();
  Type result = getResult().getType().getElementType();
  if (failed(verifySubelementPath(getOperation(), slot.elemType, getIndices(),
                                  result)))
    return failure();
  mustBeSafelyUsed.push_back({getResult(), result});
  return success();
}

LogicalResult SimRefExtractOp::ensureOnlySafeAccesses(
    const MemorySlot &slot, SmallVectorImpl<MemorySlot> &mustBeSafelyUsed,
    const DataLayout &) {
  if (getInput() != slot.ptr)
    return success();
  std::optional<unsigned> input = getPackedWidth(slot.elemType);
  Type resultType = getResult().getType().getElementType();
  std::optional<unsigned> result = getPackedWidth(resultType);
  if (!input || !result || getLowBit() > *input ||
      *result > *input - getLowBit())
    return failure();
  mustBeSafelyUsed.push_back({getResult(), resultType});
  return success();
}

LogicalResult SimRefDynExtractOp::ensureOnlySafeAccesses(
    const MemorySlot &slot, SmallVectorImpl<MemorySlot> &mustBeSafelyUsed,
    const DataLayout &) {
  if (getInput() != slot.ptr)
    return success();
  Type resultType = getResult().getType().getElementType();
  if (!getPackedWidth(slot.elemType) || !getPackedWidth(resultType))
    return failure();
  mustBeSafelyUsed.push_back({getResult(), resultType});
  return success();
}

LogicalResult SimRefArrayElementOp::ensureOnlySafeAccesses(
    const MemorySlot &slot, SmallVectorImpl<MemorySlot> &mustBeSafelyUsed,
    const DataLayout &) {
  if (getInput() != slot.ptr)
    return success();
  Type resultType = getResult().getType().getElementType();
  if (!isa<PackedArrayType, UnpackedArrayType>(slot.elemType) ||
      getAggregateElementType(slot.elemType, 0) != resultType)
    return failure();
  mustBeSafelyUsed.push_back({getResult(), resultType});
  return success();
}

LogicalResult SimRefExtractOp::verify() {
  Type inputType = getInput().getType().getElementType();
  Type resultType = getResult().getType().getElementType();
  // A view of two-state storage inside a four-state union.
  if (auto view = dyn_cast<UnpackedUnionType>(resultType)) {
    if (view.getIsTagged() || getLowBit() != 0 ||
        !llvm::any_of(view.getFields(),
                      [&](Attribute field) {
                        return cast<FieldAttr>(field).getType() == inputType;
                      }) ||
        getProvenanceSpan(view) != getProvenanceSpan(inputType))
      return emitOpError(
          "a union view must cover exactly the input and have it as a member");
    return success();
  }
  Type inputScalar = getPackedScalarType(inputType);
  Type resultScalar = getPackedScalarType(resultType);
  bool addsUnknownBits = isa_and_nonnull<IntegerType>(inputScalar) &&
                         isa_and_nonnull<LogicType>(resultScalar);
  if (!addsUnknownBits &&
      failed(verifyMatchingStateDomain(*this, inputType, resultType)))
    return failure();
  auto input = getPackedWidth(inputType);
  auto result = getPackedWidth(resultType);
  if (!input || !result || getLowBitAttr().getValue().isNegative() ||
      getLowBitAttr().getValue().getZExtValue() + *result > *input)
    return emitOpError("constant selection is outside the input element width");
  return success();
}

LogicalResult SimOverrideOp::verify() {
  Type elementType;
  if (auto reference = dyn_cast<RefType>(getTarget().getType()))
    elementType = reference.getElementType();
  else if (auto reference = dyn_cast<ManagedRefType>(getTarget().getType()))
    elementType = reference.getElementType();
  else if (auto net = dyn_cast<NetType>(getTarget().getType()))
    elementType = net.getElementType();
  else
    return emitOpError("target must be a static reference or built-in net");
  if (getIsAssign() && !isa<RefType, ManagedRefType>(getTarget().getType()))
    return emitOpError("procedural assign requires a variable reference");
  if (elementType != getValue().getType())
    return emitOpError("target element type must match the override value");
  if (!getOverrideBitWidth(elementType))
    return emitOpError("requires a fixed-width executable value");
  return success();
}

LogicalResult SimDynamicOverrideOp::verify() {
  Type elementType;
  if (auto reference = dyn_cast<RefType>(getTarget().getType()))
    elementType = reference.getElementType();
  else if (auto reference = dyn_cast<ManagedRefType>(getTarget().getType()))
    elementType = reference.getElementType();
  else if (auto net = dyn_cast<NetType>(getTarget().getType()))
    elementType = net.getElementType();
  else
    return emitOpError("target must be a static reference or built-in net");
  if (getIsAssign() && !isa<RefType, ManagedRefType>(getTarget().getType()))
    return emitOpError("procedural assign requires a variable reference");
  if (elementType != getValue().getType())
    return emitOpError("target element type must match the override value");
  if (!getOverrideBitWidth(elementType))
    return emitOpError("requires a fixed-width executable value");
  return success();
}

template <typename Root>
static bool collectRoots(Value reference, SmallVectorImpl<Root> &roots) {
  SmallVector<Value> pending{reference};
  DenseSet<Value> seen;
  size_t start = roots.size();
  while (!pending.empty()) {
    Value value = pending.pop_back_val();
    if (!seen.insert(value).second)
      continue;
    if (auto root = value.getDefiningOp<Root>()) {
      roots.push_back(root);
      continue;
    }
    auto argument = dyn_cast<BlockArgument>(value);
    if (!argument || argument.getOwner()->hasNoPredecessors())
      return false;
    for (Block *predecessor : argument.getOwner()->getPredecessors()) {
      auto branch = dyn_cast<BranchOpInterface>(predecessor->getTerminator());
      if (!branch)
        return false;
      for (unsigned index = 0; index != branch->getNumSuccessors(); ++index) {
        if (branch->getSuccessor(index) != argument.getOwner())
          continue;
        SuccessorOperands operands = branch.getSuccessorOperands(index);
        unsigned lane = argument.getArgNumber();
        if (lane >= operands.size() || operands.isOperandProduced(lane))
          return false;
        pending.push_back(operands[lane]);
      }
    }
  }
  return roots.size() != start;
}

bool collectWholeStorageRoots(Value reference,
                              SmallVectorImpl<SimContextStorageOp> &roots) {
  return collectRoots(reference, roots);
}

bool isLocalAllocation(Value reference) {
  SmallVector<SimRefAllocOp> roots;
  return collectRoots(reference, roots);
}

/// Whether `array` is one that was just created, a copy of one, or `replaced`.
static bool isNewArray(Value array, Value replaced) {
  SmallVector<Value> pending{array};
  llvm::SmallPtrSet<Value, 4> seen;
  while (!pending.empty()) {
    Value value = pending.pop_back_val();
    if (value == replaced || !seen.insert(value).second)
      continue;
    // Only an empty, unmodified container can stand for the null value.
    // A method can change the contents without changing the SSA value.
    for (Operation *user : value.getUsers())
      if (!isa<SimContainerCloneOp, BranchOpInterface>(user) &&
          !(value == array &&
            isa<SimRefStoreOp, SimManagedStoreOp, SimArgumentRefStoreOp>(user)))
        return false;
    if (auto create = value.getDefiningOp<SimContainerCreateOp>()) {
      if (!matchPattern(create.getSize(), m_Zero()))
        return false;
      continue;
    }
    if (auto create = value.getDefiningOp<SimContainerCreateLikeOp>()) {
      if (!matchPattern(create.getSize(), m_Zero()))
        return false;
      continue;
    }
    if (value.getDefiningOp<SimAssocCreateOp>())
      continue;
    if (auto copy = value.getDefiningOp<SimContainerCloneOp>()) {
      pending.push_back(copy->getOperand(0));
      continue;
    }
    auto argument = dyn_cast<BlockArgument>(value);
    if (!argument || argument.getOwner()->isEntryBlock())
      return false;
    Block *block = argument.getOwner();
    for (auto it = block->pred_begin(), end = block->pred_end(); it != end;
         ++it) {
      auto branch = dyn_cast<BranchOpInterface>((*it)->getTerminator());
      Value incoming =
          branch ? branch.getSuccessorOperands(
                       it.getSuccessorIndex())[argument.getArgNumber()]
                 : Value{};
      if (!incoming)
        return false;
      pending.push_back(incoming);
    }
  }
  return true;
}

bool makesReferencedElement(Operation *operation) {
  if (!has<metadata::MakesReferencedElement>(operation) ||
      !isa<SimRefStoreOp, SimManagedStoreOp, SimArgumentRefStoreOp>(operation))
    return false;
  Value stored = operation->getOperand(0), reference = operation->getOperand(1);
  // The runtime refuses a store through a path in the Postponed region if the
  // array is one of the design.
  auto path = reference.getDefiningOp<SimArgumentRefFromPathOp>();
  if (path && path.getInput().getDefiningOp<SimReferencePathAssocOp>())
    return true;
  if (!isa<DynamicArrayType, QueueType, AssocArrayType>(stored.getType()))
    return false;
  // The store runs only if the array that it replaces is null.
  Block *block = operation->getBlock();
  Block *before = block->getSinglePredecessor();
  auto branch =
      before ? dyn_cast<cf::CondBranchOp>(before->getTerminator()) : nullptr;
  if (!branch || branch.getTrueDest() != block)
    return false;
  SmallVector<Value, 2> conditions{branch.getCondition()};
  if (auto both = branch.getCondition().getDefiningOp<arith::AndIOp>())
    conditions.assign({both.getLhs(), both.getRhs()});
  return llvm::any_of(conditions, [&](Value value) {
    auto isNull = value.getDefiningOp<SimManagedIsNullOp>();
    if (!isNull || !isNewArray(stored, isNull.getInput()))
      return false;
    Operation *load = isNull.getInput().getDefiningOp();
    return path || (isa_and_nonnull<SimRefLoadOp, SimManagedLoadOp,
                                    SimArgumentRefLoadOp>(load) &&
                    load->getOperand(0) == reference);
  });
}

LogicalResult SimPowerNBAOp::verify() {
  if (!getPackedWidth(getValue().getType()) ||
      getBacking().getType().getElementType() != getValue().getType() ||
      getVisible().getType() != getBacking().getType())
    return emitOpError(
        "requires matching packed value, backing, and output types");
  if (!getDomainEpochRef().getType().getElementType().isInteger(64) ||
      !getStrategyEpochRef().getType().getElementType().isInteger(64))
    return emitOpError("requires i64 epoch references");
  if (!getOperation()->getParentOfType<SimDesignOp>())
    return emitOpError("requires whole design/static storage references");
  // Fixed64 handles preserve a complete declaration's bounds. Check shape
  // locally; the enclosing design checks lifetimes with its shared ID index.
  SmallVector<SimContextStorageOp> roots;
  for (Value reference :
       {getBacking(), getVisible(), getDomainEpochRef(), getStrategyEpochRef()})
    if (!collectWholeStorageRoots(reference, roots))
      return emitOpError("requires whole design/static storage references");
  auto binding = getGuard().getDefiningOp<SimObserverBindOp>();
  if (!binding || !binding.getCaptures().empty() ||
      !getGuard().getType().getResultType().isInteger(1))
    return emitOpError("guard must be a capture-free i1 observer binding");
  return success();
}

static LogicalResult verifyPowerNBAGuard(Operation *operation, Value guard,
                                         SymbolTableCollection &symbols) {
  auto binding = guard.getDefiningOp<SimObserverBindOp>();
  if (!binding)
    return success(); // The local verifier diagnoses this first.
  auto evaluator = symbols.lookupNearestSymbolFrom<SimFuncOp>(
      binding, binding.getEvaluatorAttr());
  if (!evaluator || evaluator.getEntryKind() != EntryKind::Observer ||
      evaluator.isExternal())
    return operation->emitOpError(
        "guard evaluator must name a defined simulation observer");
  WalkResult readonly = evaluator.walk([&](Operation *op) {
    if (op == evaluator.getOperation() || isMemoryEffectFree(op))
      return WalkResult::advance();
    auto effects = dyn_cast<MemoryEffectOpInterface>(op);
    SmallVector<MemoryEffects::EffectInstance> list;
    if (effects)
      effects.getEffects(list);
    if (effects && llvm::all_of(list, [](const auto &effect) {
          return isa<MemoryEffects::Read>(effect.getEffect());
        }))
      return WalkResult::advance();
    return WalkResult::interrupt();
  });
  if (readonly.wasInterrupted())
    return operation->emitOpError("guard evaluator must be read-only");
  return success();
}

LogicalResult SimPowerNBAOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyPowerNBAGuard(getOperation(), getGuard(), symbols);
}

// IEEE 1800-2023 11.5.1/7.4.5: a raw bounded write may reach integral
// leaves, never ownership-bearing or opaque runtime handles. Inspect interned
// element types once, including fixed arrays and repeated record members.
std::optional<bool> integralStorageDomain(Type root) {
  SmallVector<Type> pending{root};
  DenseSet<Type> seen;
  bool fourState = false;
  while (!pending.empty()) {
    Type type = pending.pop_back_val();
    if (!seen.insert(type).second)
      continue;
    if (isa<IntegerType>(type))
      continue;
    if (isa<LogicType>(type)) {
      fourState = true;
      continue;
    }
    if (auto array = dyn_cast<PackedArrayType>(type)) {
      pending.push_back(array.getElementType());
      continue;
    }
    if (auto array = dyn_cast<UnpackedArrayType>(type)) {
      pending.push_back(array.getElementType());
      continue;
    }
    if (!isAggregateType(type))
      return std::nullopt;
    for (unsigned index = 0, size = getAggregateNumElements(type);
         index != size; ++index)
      pending.push_back(getAggregateElementType(type, index));
  }
  return fourState;
}

LogicalResult SimPowerNBAViewOp::verify() {
  auto valueDomain = integralStorageDomain(getValue().getType());
  auto rootDomain = integralStorageDomain(getRoot().getType().getElementType());
  if (!getPackedWidth(getValue().getType()) ||
      !getOverrideBitWidth(getRoot().getType().getElementType()) ||
      !valueDomain || !rootDomain)
    return emitOpError(
        "requires a packed value and fixed-width integral storage root");
  if (*valueDomain != *rootDomain)
    return emitOpError("value and root must use the same state domain");
  if (!getDomainEpochRef().getType().getElementType().isInteger(64) ||
      !getStrategyEpochRef().getType().getElementType().isInteger(64))
    return emitOpError("requires i64 epoch references");
  SmallVector<SimContextStorageOp> roots;
  if (!getOperation()->getParentOfType<SimDesignOp>())
    return emitOpError("requires whole design/static storage references");
  for (Value reference :
       {getRoot(), getDomainEpochRef(), getStrategyEpochRef()})
    if (!collectWholeStorageRoots(reference, roots))
      return emitOpError("requires whole design/static storage references");
  auto binding = getGuard().getDefiningOp<SimObserverBindOp>();
  if (!binding || !binding.getCaptures().empty() ||
      !getGuard().getType().getResultType().isInteger(1))
    return emitOpError("guard must be a capture-free i1 observer binding");
  return success();
}

LogicalResult
SimPowerNBAViewOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return verifyPowerNBAGuard(getOperation(), getGuard(), symbols);
}

LogicalResult SimNBAEnqueueOp::verify() {
  Type elementType;
  if (auto reference = dyn_cast<RefType>(getDestination().getType()))
    elementType = reference.getElementType();
  else if (auto driver = dyn_cast<DriverType>(getDestination().getType()))
    elementType = driver.getElementType();
  else
    return emitOpError("destination must be a reference or net driver");
  if (elementType != getValue().getType())
    return emitOpError("destination element type must match the value");
  SmallVector<ManagedHandleSlot> slots;
  if (!getManagedHandleSlots(getValue().getType(), slots))
    return emitOpError("value has no supported canonical managed-root layout");
  if (!slots.empty() && !isManagedHandleType(getValue().getType()))
    return emitOpError(
        "aggregate values containing managed handles are not yet supported");
  if (getClockingOutputAttr()) {
    if (!getOverrideBitWidth(getValue().getType()))
      return emitOpError(
          "clocking output resolution requires a fixed-width value");
    if (getClockingOutputAttr().getValue().getZExtValue() == UINT64_MAX)
      return emitOpError("clocking output identity is reserved");
  }
  return success();
}

LogicalResult SimReleaseOverrideOp::verify() {
  Type elementType;
  if (auto reference = dyn_cast<RefType>(getTarget().getType()))
    elementType = reference.getElementType();
  else if (auto reference = dyn_cast<ManagedRefType>(getTarget().getType()))
    elementType = reference.getElementType();
  else if (auto net = dyn_cast<NetType>(getTarget().getType()))
    elementType = net.getElementType();
  else
    return emitOpError("target must be a static reference or built-in net");
  if (getIsAssign() && !isa<RefType, ManagedRefType>(getTarget().getType()))
    return emitOpError("procedural deassign requires a variable reference");
  if (getReevaluated() &&
      (getIsAssign() || !isa<RefType>(getTarget().getType())))
    return emitOpError(
        "only a release of a static variable reference is reevaluated");
  if (!getOverrideBitWidth(elementType))
    return emitOpError("requires a fixed-width executable value");
  return success();
}

LogicalResult SimNetExtractOp::verify() {
  Type inputType = getInput().getType().getElementType();
  Type resultType = getResult().getType().getElementType();
  if (isa<UnpackedStructType, UnpackedUnionType>(inputType)) {
    // The view must name an entire declared field, including its type.
    // Padding between fields belongs to the storage layout.
    for (unsigned i = 0, count = getAggregateNumElements(inputType); i < count;
         ++i) {
      if (getAggregateElementType(inputType, i) != resultType)
        continue;
      auto field = getAggregateProvenanceSubelement(inputType, i);
      if (field && getLowBit() == field->first)
        return success();
    }
    return emitOpError(
        "aggregate selection must identify one exact unpacked field");
  }
  if (auto array = dyn_cast<UnpackedArrayType>(inputType)) {
    if (getLowBitAttr().getValue().isNegative())
      return emitOpError(
          "aggregate selection must identify one exact unpacked array element");
    unsigned count = getAggregateNumElements(array);
    // A part of the array has the same elements and starts at one of them.
    if (auto part = dyn_cast<UnpackedArrayType>(resultType);
        part && count != 0 && getAggregateElementType(array, 0) != part &&
        part.getElementType() == array.getElementType()) {
      unsigned partCount = getAggregateNumElements(part);
      if (partCount == 0 || partCount > count)
        return emitOpError("part of an array exceeds the array");
      if (partCount > 1 && getAggregateProvenanceSubelement(part, 1) !=
                               getAggregateProvenanceSubelement(array, 1))
        return emitOpError("part of an array has another element layout");
      count -= partCount - 1;
      resultType = array.getElementType();
    }
    if (count == 0 || getAggregateElementType(array, 0) != resultType)
      return emitOpError(
          "aggregate selection must identify one exact unpacked array element");
    uint64_t lowBit = getLowBitAttr().getValue().getZExtValue();
    auto first = getAggregateProvenanceSubelement(array, 0);
    if (!first || lowBit < first->first)
      return emitOpError(
          "aggregate selection must identify one exact unpacked array element");
    uint64_t ordinal = 0;
    if (count == 1) {
      if (lowBit != first->first)
        return emitOpError(
            "aggregate selection must identify one exact unpacked array "
            "element");
    } else {
      auto second = getAggregateProvenanceSubelement(array, 1);
      if (!second || second->first <= first->first)
        return emitOpError(
            "aggregate selection must identify one exact unpacked array "
            "element");
      uint64_t stride = second->first - first->first;
      uint64_t relative = lowBit - first->first;
      if (relative % stride != 0)
        return emitOpError(
            "aggregate selection must identify one exact unpacked array "
            "element");
      ordinal = relative / stride;
      if (ordinal >= count)
        return emitOpError(
            "aggregate selection must identify one exact unpacked array "
            "element");
    }
    auto selected =
        getAggregateProvenanceSubelement(array, static_cast<unsigned>(ordinal));
    if (!selected || selected->first != lowBit ||
        getAggregateElementType(array, static_cast<unsigned>(ordinal)) !=
            resultType)
      return emitOpError(
          "aggregate selection must identify one exact unpacked array element");
    return success();
  }
  if (failed(verifyMatchingStateDomain(*this, inputType, resultType)))
    return failure();
  auto input = getPackedWidth(inputType);
  auto result = getPackedWidth(resultType);
  if (!input || !result || getLowBitAttr().getValue().isNegative() ||
      getLowBitAttr().getValue().getZExtValue() + *result > *input)
    return emitOpError("constant selection is outside the input element width");
  return success();
}

LogicalResult SimNetCountDriversOp::verify() {
  std::optional<unsigned> width =
      getPackedWidth(getNet().getType().getElementType());
  if (!width || *width != 1)
    return emitOpError("requires a scalar net or one-bit net view");
  return success();
}

static LogicalResult verifyPassSwitchId(Operation *op, IntegerAttr attr) {
  if (failed(verifyNonnegative(op, attr, "pass-switch ID")))
    return failure();
  if (attr.getValue().getZExtValue() >= std::numeric_limits<uint32_t>::max())
    return op->emitOpError("pass-switch ID must be less than 4294967295");
  return success();
}

LogicalResult SimPassSwitchControlOp::verify() {
  return verifyPassSwitchId(*this, getPassSwitchIdAttr());
}

LogicalResult SimPassSwitchControlDelayedOp::verify() {
  return verifyPassSwitchId(*this, getPassSwitchIdAttr());
}

LogicalResult SimMosDriveDelayedOp::verify() {
  return verifyPassSwitchId(*this, getPassSwitchIdAttr());
}

// The bank storage may be integer, but delay selection always observes the
// logical gate transition, including turn-off.
LogicalResult SimDriverDriveInertialStrengthPairOp::verify() {
  Type type = getLowDriver().getType().getElementType();
  if (type != getHighDriver().getType().getElementType() ||
      type != getLowValue().getType() || type != getHighValue().getType())
    return emitOpError("requires matching driver and bank value types");
  auto transition = dyn_cast<LogicType>(getTransitionValue().getType());
  if (!isa<IntegerType, LogicType>(type) || !transition ||
      getPackedWidth(type) != transition.getWidth())
    return emitOpError("requires a four-state transition of the bank width");
  return success();
}

/// IEEE 1800-2023 11.5.1: a selection wider than its input is never inside of
/// it. Only a nonblocking update knows both widths and clips the write.
static bool hasOnlyNBADestinationUses(Value view) {
  return llvm::all_of(view.getUsers(), [&](Operation *user) {
    auto nba = dyn_cast<SimNBAEnqueueOp>(user);
    return nba && nba.getDestination() == view;
  });
}

LogicalResult SimRefDynExtractOp::verify() {
  Type inputType = getInput().getType().getElementType();
  Type resultType = getResult().getType().getElementType();
  if (failed(verifyNormalizedIndex(*this, getLowBit().getType())) ||
      failed(verifyMatchingStateDomain(*this, inputType, resultType)))
    return failure();
  auto input = getPackedWidth(inputType);
  auto result = getPackedWidth(resultType);
  if (!input || !result)
    return emitOpError("input and result require fixed packed widths");
  if (*result > *input && !hasOnlyNBADestinationUses(getResult()))
    return emitOpError(
        "overhanging result is only valid as an NBA destination");
  return success();
}

LogicalResult SimDriverReadOp::verify() {
  Type element = getDriver().getType().getElementType();
  Type result = getResult().getType();
  if (element == result)
    return success();
  auto logic = dyn_cast<LogicType>(result);
  if (logic && getPackedWidth(element) == logic.getWidth())
    return success();
  return emitOpError("expected driver element type or its packed logic type");
}

LogicalResult SimDriverExtractOp::verify() {
  Type inputType = getInput().getType().getElementType();
  Type resultType = getResult().getType().getElementType();
  if (failed(verifyMatchingStateDomain(*this, inputType, resultType)))
    return failure();
  auto input = getPackedWidth(inputType);
  auto result = getPackedWidth(resultType);
  if (!input || !result || getLowBitAttr().getValue().isNegative() ||
      getLowBitAttr().getValue().getZExtValue() + *result > *input)
    return emitOpError("constant selection is outside the input element width");
  return success();
}

LogicalResult SimDriverDynExtractOp::verify() {
  Type inputType = getInput().getType().getElementType();
  Type resultType = getResult().getType().getElementType();
  if (failed(verifyNormalizedIndex(*this, getLowBit().getType())) ||
      failed(verifyMatchingStateDomain(*this, inputType, resultType)))
    return failure();
  auto input = getPackedWidth(inputType);
  auto result = getPackedWidth(resultType);
  if (!input || !result)
    return emitOpError("input and result require fixed packed widths");
  if (*result > *input && !hasOnlyNBADestinationUses(getResult()))
    return emitOpError(
        "overhanging result is only valid as an NBA destination");
  return success();
}

} // namespace talos::sim
