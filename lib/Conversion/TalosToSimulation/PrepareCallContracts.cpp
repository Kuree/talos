//===- PrepareCallContracts.cpp - Call contracts and final captures -------===//
//
// Freezes what depends on the final capture sets: each observer's capture and
// dependency lists, the evaluator ABI of path conditions, and the contract of
// each call: its callee with its sorted read, written and callee capture
// paths, dispatch, DPI and formal metadata, and the rand_mode,
// constraint_mode, object RNG and randomize() contracts. Also finds the
// constructor that a `new` expression runs, for the code-unit phases.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

// Storage reports changes to every part of a fixed value (4.9.2). A
// fixed array of handles can also change behind one of its handles.
static bool storageReportsChanges(Type type) {
  if (!type)
    return false;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return storageReportsChanges(array.getElementType());
  if (isa<sim::UnpackedStructType, sim::UnpackedUnionType>(type)) {
    for (unsigned i = 0, n = sim::getAggregateNumElements(type); i < n; ++i)
      if (!storageReportsChanges(sim::getAggregateElementType(type, i)))
        return false;
    return true;
  }
  return sim::getPackedWidth(type) || isa<FloatType, sim::StringType>(type);
}

// A container at a known address needs just one watch if it is always
// read. Follow eager operands (11.3.5) and direct returns of functions.
// Leave other calls and conditional reads to the reporting evaluator.
static bool readsEveryTime(
    Operation *expression, StringRef path,
    function_ref<Operation *(semantic::SVCallExpressionOp)> resolve) {
  if (isa<semantic::SVNamedValueExpressionOp,
          semantic::SVHierarchicalValueExpressionOp>(expression)) {
    auto ref = getBindingReference(expression);
    return ref && ref->path == path;
  }
  if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression)) {
    using Op = semantic::SVBinaryOperator;
    auto kind = binary.getOperatorKind();
    if (kind == Op::LogicalAnd || kind == Op::LogicalOr ||
        kind == Op::LogicalImplication)
      return false;
  } else if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression)) {
    if (!call.getIsSystemCall()) {
      if (!resolve || call.getHasThisClass())
        return false;
      auto *callee = resolve(call);
      if (!callee)
        return false;
      auto body = getChildren(callee);
      llvm::erase_if(body, [](Operation *op) {
        auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
        return variable && variable.getIsCompilerGenerated() &&
               getChildren(op).empty();
      });
      return body.size() == 1 && isa<semantic::SVReturnStatementOp>(body[0]) &&
             readsEveryTime(body[0], path, nullptr);
    }
    if (!call.getIsBuiltinMethod())
      return false;
    auto operands = getChildren(call);
    return !operands.empty() && readsEveryTime(operands[0], path, resolve);
  } else if (!isa<semantic::SVConversionExpressionOp,
                  semantic::SVElementSelectExpressionOp,
                  semantic::SVRangeSelectExpressionOp,
                  semantic::SVUnaryExpressionOp, semantic::SVReturnStatementOp>(
                 expression))
    return false;
  return llvm::any_of(getChildren(expression), [&](Operation *child) {
    return readsEveryTime(child, path, resolve);
  });
}

static void freezeReadWindows(Builder &builder, Operation *call,
                              ArrayRef<Operation *> readers,
                              const PreparedCaptures &preparedCaptures) {
  llvm::StringMap<SmallVector<int64_t>> windows;
  llvm::StringSet<> readWhole;
  for (Operation *reader : readers)
    if (auto found = preparedCaptures.readWindows.find(reader);
        found != preparedCaptures.readWindows.end())
      for (const auto &read : found->second) {
        // An empty list means that the function reads only the sample.
        auto &parts = windows[read.getKey()];
        for (auto [offset, width, toBits] : read.second) {
          if (width == UINT64_MAX)
            readWhole.insert(read.getKey());
          int64_t bits = static_cast<int64_t>(width);
          llvm::append_values(parts, static_cast<int64_t>(offset),
                              toBits ? -bits : bits);
        }
      }
  SmallVector<NamedAttribute> readWindows;
  for (const auto &read : windows)
    if (!readWhole.contains(read.getKey()))
      readWindows.push_back(builder.getNamedAttr(
          read.getKey(), builder.getDenseI64ArrayAttr(read.second)));
  if (!readWindows.empty())
    sim::set<sim::metadata::CalleeReadWindows>(
        call, builder.getDictionaryAttr(readWindows));
}

void DesignPreparation::freezeFinalCaptures() {
  // The capture sets are final from here on.
  llvm::DenseMap<Attribute, Operation *> observed;

  for (PreparedUnit &unit : units) {
    if (unit.entryKind != sim::EntryKind::Observer)
      continue;
    SmallVector<Attribute> captures;
    SmallVector<Attribute> dependencies;
    for (auto &capture : unitCaptures[unit.source]) {
      captures.push_back(builder.getStringAttr(capture.first));
      if (unitReadCaptures[unit.source].contains(capture.first))
        dependencies.push_back(builder.getStringAttr(capture.first));
    }
    for (const PreparedLocal &local : observerLocalCaptures[unit.source]) {
      captures.push_back(builder.getStringAttr(local.path));
      if (observerReadLocals[unit.source].contains(local.path))
        dependencies.push_back(builder.getStringAttr(local.path));
    }
    for (const PreparedLocal &value : observerValueCaptures[unit.source])
      captures.push_back(builder.getStringAttr(value.path));
    if (schedule::has<schedule::Field::OverrideEvaluator>(unit.source)) {
      freezeReadWindows(builder, unit.source->getParentOp(), unit.source,
                        preparedCaptures);
      // A function may replace the source it just read. Bind named
      // containers and properties through the variable at suspension, after
      // every call in the expression has finished (4.9.2, 10.6).
      llvm::StringSet<> rebound;
      bool replacesHandle = false;
      for (auto &[path, descriptor] : unitCaptures[unit.source]) {
        Type type = descriptor.type;
        if (!type || !unitWrittenCaptures[unit.source].contains(path) ||
            !unitReadCaptures[unit.source].contains(path))
          continue;
        if (isa<sim::ClassHandleType>(type))
          replacesHandle = true;
        else if (storageReportsChanges(sim::getContainerElement(type)))
          rebound.insert(path);
      }
      if (!rebound.empty())
        sim::set<sim::metadata::CalleeWrittenCaptures>(
            unit.source->getParentOp(), sortedPaths(rebound));

      llvm::SetVector<Attribute> fields;
      bool namedFields = true;
      if (replacesHandle ||
          preparedCaptures.writesThroughHandle.contains(unit.source)) {
        llvm::SetVector<Operation *> readers;
        readers.insert(unit.source);
        for (unsigned i = 0; i < readers.size(); ++i)
          readers[i]->walk<WalkOrder::PreOrder>([&](Operation *op) {
            if (isa<semantic::SVProceduralAssignStatementOp>(op))
              return WalkResult::skip();
            if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op)) {
              if (!call.getIsSystemCall()) {
                auto *callee = resolveDirectCallee(call);
                if (callee)
                  readers.insert(callee);
                if (!callee || call.getHasThisClass())
                  namedFields = false;
              }
            }
            auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(op);
            if (!member)
              return WalkResult::advance();
            // Collect the complete property path once at the outermost
            // member. A store by itself contributes no read.
            auto *parent = member->getParentOp();
            if (isa<semantic::SVMemberAccessExpressionOp>(parent))
              return WalkResult::advance();
            if (auto store =
                    dyn_cast<semantic::SVAssignmentExpressionOp>(parent);
                store && !store.getOperatorKind() &&
                getChildren(store).front() == op)
              return WalkResult::advance();
            SmallVector<Attribute> path;
            Operation *base = op;
            while (auto part =
                       dyn_cast<semantic::SVMemberAccessExpressionOp>(base)) {
              auto field = classFieldSymbols.lookup(semanticSymbols.lookup(
                  part.getReferencedSymbol().getLeafReference()));
              if (!field)
                break;
              path.push_back(field);
              base = getChildren(part).front();
            }
            auto name = getBindingReference(base);
            if (path.empty() || !name ||
                !unitReadCaptures[unit.source].contains(name->path)) {
              namedFields = false;
              return WalkResult::advance();
            }
            path.push_back(builder.getStringAttr(name->path));
            std::reverse(path.begin(), path.end());
            fields.insert(builder.getArrayAttr(path));
            return WalkResult::advance();
          });
        if (!fields.empty())
          sim::set<sim::metadata::CalleeReadCaptures>(
              unit.source->getParentOp(),
              builder.getArrayAttr(fields.getArrayRef()));
      }
      auto needsReports = [&](const auto &capture) {
        Type type = capture.second.type;
        if (storageReportsChanges(type) ||
            !unitReadCaptures[unit.source].contains(capture.first))
          return false;
        // A copy of a handle reads nothing in the object (8.12).
        if (isa_and_nonnull<sim::ClassHandleType>(type) &&
            isa<semantic::SVNamedValueExpressionOp,
                semantic::SVHierarchicalValueExpressionOp>(unit.source))
          return false;
        // In a reporting copy the loads for a nested assignment also
        // report reads. They need a collection of their own (4.9.2).
        if (unit.source->getParentOfType<semantic::SVSubroutineSymbolOp>())
          return true;
        if (rebound.contains(capture.first) ||
            (namedFields && !fields.empty() &&
             (isa_and_nonnull<sim::ClassHandleType>(type) ||
              (type && storageReportsChanges(sim::getContainerElement(type))))))
          return false;
        if (!type || !storageReportsChanges(sim::getContainerElement(type)))
          return true;
        return !readsEveryTime(unit.source, capture.first,
                               [&](semantic::SVCallExpressionOp call) {
                                 return resolveDirectCallee(call);
                               });
      };
      if (llvm::any_of(unitCaptures[unit.source], needsReports) ||
          llvm::any_of(observerLocalCaptures[unit.source],
                       [](const PreparedLocal &local) {
                         return local.argumentRef ||
                                !storageReportsChanges(local.type);
                       }) ||
          !observerValueCaptures[unit.source].empty())
        sim::mark<sim::metadata::ReportsManagedReads>(unit.source);
    }
    auto *parent = unit.source->getParentOp();
    bool wait = isa<semantic::SVWaitStatementOp>(parent);
    bool event = isa<semantic::SVSignalEventControlOp>(parent);
    if ((wait || event) &&
        sim::has<sim::metadata::ReportsManagedReads>(unit.source) &&
        observerLocalCaptures[unit.source].empty() &&
        observerValueCaptures[unit.source].empty() &&
        !preparedCaptures.mayRunForeignCode.contains(unit.source)) {
      // Calls with only fixed inputs need no collection. A wait condition
      // can also name an unconditionally read container directly when it
      // suspends. The observer still reports on subsequent evaluations.
      bool needsReports =
          llvm::any_of(unitCaptures[unit.source], [&](auto &capture) {
            Type type = capture.second.type;
            if (storageReportsChanges(type))
              return false;
            return !wait || !type ||
                   !storageReportsChanges(sim::getContainerElement(type)) ||
                   !readsEveryTime(unit.source, capture.first,
                                   [&](semantic::SVCallExpressionOp call) {
                                     return resolveDirectCallee(call);
                                   });
          });
      // A function can also read properties of a temporary object, e.g.
      // after calling its constructor. No captured variable names it.
      if (!needsReports) {
        llvm::SetVector<Operation *> readers;
        readers.insert(unit.source);
        for (unsigned i = 0; i < readers.size() && !needsReports; ++i)
          needsReports =
              readers[i]
                  ->walk([&](Operation *op) {
                    if (isa<semantic::SVNewClassExpressionOp,
                            semantic::SVNewCovergroupExpressionOp>(op))
                      return WalkResult::interrupt();
                    auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
                    if (!call || call.getIsSystemCall())
                      return WalkResult::advance();
                    auto *callee = resolveDirectCallee(call);
                    if (!callee || call.getHasThisClass())
                      return WalkResult::interrupt();
                    readers.insert(callee);
                    return WalkResult::advance();
                  })
                  .wasInterrupted();
      }
      if (needsReports)
        sim::mark<sim::metadata::ReportsCalleeReads>(parent);
    } else if (wait || event) {
      sim::mark<sim::metadata::ReportsCalleeReads>(parent);
    }
    sim::set<sim::metadata::ObserverCaptures>(unit.source,
                                              builder.getArrayAttr(captures));
    sim::set<sim::metadata::ObserverDependencies>(
        unit.source, builder.getArrayAttr(dependencies));
    if (auto evaluator = sim::get<sim::metadata::Observer>(unit.source))
      observed.try_emplace(evaluator, unit.source);
  }
  // A randsequence statement runs a copy of its productions, made before the
  // capture sets were final.
  semanticRoot->walk([&](semantic::SVFrozenRandSeqProductionOp production) {
    production->walk([&](Operation *expression) {
      Attribute evaluator = sim::get<sim::metadata::Observer>(expression);
      Operation *source = evaluator ? observed.lookup(evaluator) : nullptr;
      if (!source || source == expression)
        return;
      if (sim::has<sim::metadata::ReportsManagedReads>(source))
        sim::mark<sim::metadata::ReportsManagedReads>(expression);
      sim::set<sim::metadata::ObserverCaptures>(
          expression, sim::get<sim::metadata::ObserverCaptures>(source));
      sim::set<sim::metadata::ObserverDependencies>(
          expression, sim::get<sim::metadata::ObserverDependencies>(source));
    });
  });

  for (PreparedTimingPath &rule : preparedTimingPaths) {
    if (!rule.conditionNode)
      continue;
    auto found = timingConditions.find(*rule.conditionNode);
    auto evaluator = found == timingConditions.end()
                         ? FlatSymbolRefAttr{}
                         : sim::get<sim::metadata::Observer>(found->second);
    if (!evaluator) {
      emitError(getSemanticLocation(rule.declaration))
          << "cannot evaluate the specify path condition";
      invalid = true;
      continue;
    }
    rule.conditionEvaluator = evaluator;
  }
  if (invalid)
    return abort();
}

bool DesignPreparation::usesContextStorage(
    Operation *source, const std::pair<std::string, DescriptorInfo> &capture) {
  return preparedCaptures.contextStorageSources.contains(source) &&
         isContextResolvableStorage(capture.second);
}

ArrayAttr DesignPreparation::sortedPaths(const llvm::StringSet<> &set) {
  SmallVector<StringRef> paths;
  for (const auto &entry : set)
    paths.push_back(entry.getKey());
  llvm::sort(paths);
  SmallVector<Attribute> attributes;
  attributes.reserve(paths.size());
  for (StringRef path : paths)
    attributes.push_back(builder.getStringAttr(path));
  return builder.getArrayAttr(attributes);
}

ArrayAttr DesignPreparation::readCaptureAttributes(Operation *source) {
  ArrayAttr &cached = readCaptureCache[source];
  if (!cached)
    cached = sortedPaths(unitReadCaptures[source]);
  return cached;
}

ArrayAttr DesignPreparation::writtenCaptureAttributes(Operation *source) {
  ArrayAttr &cached = writtenCaptureCache[source];
  if (!cached)
    cached = sortedPaths(unitWrittenCaptures[source]);
  return cached;
}

ArrayAttr
DesignPreparation::containerReadCaptureAttributes(Operation *source) {
  ArrayAttr &cached = containerReadCaptureCache[source];
  if (!cached)
    cached = sortedPaths(preparedCaptures.containerReadDescriptors[source]);
  return cached;
}

ArrayAttr DesignPreparation::partWrittenCaptureAttributes(Operation *source) {
  ArrayAttr &cached = partWrittenCaptureCache[source];
  if (!cached)
    cached = sortedPaths(preparedCaptures.partWrittenDescriptors[source]);
  return cached;
}

ArrayAttr DesignPreparation::wholeWrittenCaptureAttributes(Operation *source) {
  ArrayAttr &cached = wholeWrittenCaptureCache[source];
  if (!cached)
    cached = sortedPaths(preparedCaptures.wholeWrittenDescriptors[source]);
  return cached;
}

ArrayAttr
DesignPreparation::nonblockingWrittenCaptureAttributes(Operation *source) {
  ArrayAttr &cached = nonblockingWrittenCaptureCache[source];
  if (!cached)
    cached =
        sortedPaths(preparedCaptures.nonblockingWrittenDescriptors[source]);
  return cached;
}

// The callee captures a caller provides: those not resolved through the
// context.
ArrayAttr DesignPreparation::calleeCaptureAttributes(Operation *source) {
  ArrayAttr &cached = calleeCaptureCache[source];
  if (cached)
    return cached;
  SmallVector<Attribute> captures;
  for (const auto &capture : unitCaptures[source])
    if (!usesContextStorage(source, capture))
      captures.push_back(builder.getStringAttr(capture.first));
  cached = builder.getArrayAttr(captures);
  return cached;
}

// What a callee reaches through a virtual interface handle, or null; most
// callees reach nothing.
ArrayAttr DesignPreparation::virtualInterfaceMembers(
    const llvm::DenseMap<Operation *, llvm::StringSet<>> &units,
    llvm::DenseMap<Operation *, ArrayAttr> &cache, Operation *source) {
  auto [cached, inserted] = cache.try_emplace(source);
  if (inserted)
    if (auto found = units.find(source);
        found != units.end() && !found->second.empty())
      cached->second = sortedPaths(found->second);
  return cached->second;
}

void DesignPreparation::setCalleeWriteContract(
    Operation *call, ArrayRef<Operation *> sources,
    ArrayRef<Operation *> conditionalSources) {
  SmallVector<Operation *> all(sources);
  llvm::append_range(all, conditionalSources);
  // Most callees write no module variable; an absent list is empty.
  auto mergeOf = [&](ArrayRef<Operation *> units, auto &&listOf) -> ArrayAttr {
    if (units.size() == 1)
      return listOf(units.front());
    llvm::SetVector<Attribute> merged;
    for (Operation *source : units)
      if (ArrayAttr list = listOf(source))
        merged.insert(list.begin(), list.end());
    return builder.getArrayAttr(merged.getArrayRef());
  };
  auto merge = [&](auto &&listOf) { return mergeOf(all, listOf); };
  auto members =
      [&](const llvm::DenseMap<Operation *, llvm::StringSet<>> &units,
          llvm::DenseMap<Operation *, ArrayAttr> &cache) {
        return merge([&](Operation *source) {
          return virtualInterfaceMembers(units, cache, source);
        });
      };
  sim::set<sim::metadata::CalleeWrittenCaptures>(
      call, merge([&](Operation *source) {
        return writtenCaptureAttributes(source);
      }));
  if (ArrayAttr part = merge([&](Operation *source) {
        return partWrittenCaptureAttributes(source);
      });
      !part.empty())
    sim::set<sim::metadata::CalleePartWrittenCaptures>(call, part);
  if (ArrayAttr whole = mergeOf(sources,
                                [&](Operation *source) {
                                  return wholeWrittenCaptureAttributes(source);
                                });
      !whole.empty())
    sim::set<sim::metadata::CalleeWholeWrittenCaptures>(call, whole);
  if (ArrayAttr nonblocking = merge([&](Operation *source) {
        return nonblockingWrittenCaptureAttributes(source);
      });
      !nonblocking.empty())
    sim::set<sim::metadata::CalleeNonblockingWrittenCaptures>(call,
                                                              nonblocking);
  if (ArrayAttr part =
          members(preparedCaptures.virtualInterfacePartWrittenMembers,
                  virtualInterfacePartWrittenCache);
      part && !part.empty())
    sim::set<sim::metadata::CalleeVirtualInterfacePartWrites>(call, part);
  auto wholeMembers = [&](Operation *source) {
    return virtualInterfaceMembers(
        preparedCaptures.virtualInterfaceWholeWrittenMembers,
        virtualInterfaceWholeWrittenCache, source);
  };
  if (ArrayAttr whole = mergeOf(sources, wholeMembers); whole && !whole.empty())
    sim::set<sim::metadata::CalleeVirtualInterfaceWholeWrites>(call, whole);
  if (ArrayAttr nonblocking =
          members(preparedCaptures.virtualInterfaceNonblockingWrittenMembers,
                  virtualInterfaceNonblockingWrittenCache);
      nonblocking && !nonblocking.empty())
    sim::set<sim::metadata::CalleeVirtualInterfaceNonblockingWrites>(
        call, nonblocking);
  ArrayAttr method =
      members(preparedCaptures.virtualInterfaceMethodWrittenMembers,
              virtualInterfaceMethodWrittenCache);
  if (!conditionalSources.empty()) {
    llvm::SetVector<Attribute> written;
    if (method)
      written.insert(method.begin(), method.end());
    if (ArrayAttr whole = mergeOf(conditionalSources, wholeMembers))
      written.insert(whole.begin(), whole.end());
    method = builder.getArrayAttr(written.getArrayRef());
  }
  if (method && !method.empty())
    sim::set<sim::metadata::CalleeVirtualInterfaceMethodWrites>(call, method);
}

LogicalResult DesignPreparation::freezeRandomizeHookCaptures(
    semantic::SVCallExpressionOp call) {
  SmallVector<Operation *> hookSources;
  // Records the captures and reads of `hook`'s source subroutine.
  auto freeze =
      [&](sim::RandomizeHookAttr hook) -> FailureOr<sim::RandomizeHookAttr> {
    if (!hook)
      return hook;
    auto found = semanticSymbols.find(hook.getSource().getLeafReference());
    if (found == semanticSymbols.end()) {
      emitError(getSemanticLocation(call))
          << "randomization hook source no longer resolves";
      return failure();
    }
    hookSources.push_back(found->second);
    return sim::RandomizeHookAttr::get(context, hook.getCallee(),
                                       hook.getOwner(), hook.getSource(),
                                       calleeCaptureAttributes(found->second),
                                       readCaptureAttributes(found->second));
  };
  if (auto pre = sim::get<sim::metadata::RandomPreHook>(call)) {
    FailureOr<sim::RandomizeHookAttr> frozen = freeze(pre);
    if (failed(frozen))
      return failure();
    sim::set<sim::metadata::RandomPreHook>(call, *frozen);
  }
  if (auto post = sim::get<sim::metadata::RandomPostHook>(call)) {
    FailureOr<sim::RandomizeHookAttr> frozen = freeze(post);
    if (failed(frozen))
      return failure();
    sim::set<sim::metadata::RandomPostHook>(call, *frozen);
  }
  auto nestedHooks = sim::get<sim::metadata::RandomNestedHooks>(call);
  if (!nestedHooks) {
    if (!hookSources.empty())
      setCalleeWriteContract(call, hookSources);
    return success();
  }
  // Whether there is an object with the hooks of a contained one is not known.
  const size_t ownHooks = hookSources.size();
  SmallVector<Attribute> frozenHooks;
  for (auto hooks : nestedHooks.getAsRange<sim::RandomNestedHooksAttr>()) {
    FailureOr<sim::RandomizeHookAttr> pre = freeze(hooks.getPre());
    FailureOr<sim::RandomizeHookAttr> post = freeze(hooks.getPost());
    if (failed(pre) || failed(post))
      return failure();
    frozenHooks.push_back(sim::RandomNestedHooksAttr::get(
        context, hooks.getObject(), *pre, *post));
  }
  sim::set<sim::metadata::RandomNestedHooks>(call,
                                             builder.getArrayAttr(frozenHooks));
  if (!hookSources.empty())
    setCalleeWriteContract(call, ArrayRef(hookSources).take_front(ownHooks),
                           ArrayRef(hookSources).drop_front(ownHooks));
  return success();
}

void DesignPreparation::freezeCallContract(semantic::SVCallExpressionOp call) {
  // Virtual-interface calls are frozen while the original semantic tree is
  // still intact.  Clones inherit this contract and must not try to resolve
  // the (by then potentially erased) semantic callees again.
  if (sim::has<sim::metadata::VirtualInterfaceCallees>(call))
    return;
  if (freezeRandModeContract(call))
    return;
  if (freezeConstraintModeContract(call))
    return;
  if (freezeObjectRandomDispatch(call))
    return;
  if (freezeRandomizeContract(call)) {
    if (failed(freezeRandomizeHookCaptures(call)))
      invalid = true;
    return;
  }
  SmallVector<const PreparedVirtualInterfaceCallee *> virtualTargets =
      preparedUnits.resolveVirtualInterfaceCallees(call);
  llvm::sort(virtualTargets, [&](const auto *lhs, const auto *rhs) {
    return preparedUnits.declarations.lookup(lhs->dispatchSource).getScopeId() <
           preparedUnits.declarations.lookup(rhs->dispatchSource).getScopeId();
  });
  Operation *targetSource = resolveDirectCallee(call);
  if (!targetSource && !virtualTargets.empty())
    targetSource = virtualTargets.front()->source;
  if (!targetSource)
    return;
  auto target = directCalleeNames.find(targetSource);
  assert(target != directCalleeNames.end() &&
         "resolved direct callee has no frozen symbol");
  sim::set<sim::metadata::Callee>(
      call, FlatSymbolRefAttr::get(context, target->second));
  // Calls nested in a covergroup plan are not executable until constructor
  // and sample helpers are materialized by LowerUnit. Keep their code units
  // visible to the early SymbolDCE through a normal symbol-use attribute on
  // the always-live root. A design-level pass removes this transient
  // inventory after LowerUnit replaces the semantic calls with executable
  // simulation.call ops.
  bool coverageCall =
      bool(call->getParentOfType<semantic::SVCovergroupTypeOp>());
  if (coverageCall)
    retainedCoverageSymbols.insert(
        FlatSymbolRefAttr::get(context, target->second));
  if (coverageCall)
    for (const PreparedVirtualInterfaceCallee *record : virtualTargets)
      retainedCoverageSymbols.insert(FlatSymbolRefAttr::get(
          context, directCalleeNames.lookup(record->source)));
  if (auto targetSubroutine =
          dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
      targetSubroutine && getOwningClass(targetSubroutine) &&
      !targetSubroutine.getIsStatic().value_or(false)) {
    sim::mark<sim::metadata::ClassInstance>(call);
    // In `super.member.method()`, Slang carries the super qualifier onto
    // the outer call even though the selected member is the receiver. Only
    // a call without an explicit receiver is a direct super-method call.
    bool directSuperDispatch =
        call.getIsSuperClass() && !call.getHasThisClass();
    if (directSuperDispatch)
      sim::mark<sim::metadata::ClassSuper>(call);
    if (targetSubroutine.getIsVirtual().value_or(false) && !directSuperDispatch)
      sim::mark<sim::metadata::ClassVirtual>(call);
    if (FlatSymbolRefAttr method =
            classMethodSymbols.lookup(targetSubroutine)) {
      sim::set<sim::metadata::ClassMethod>(call, method);
      if (coverageCall)
        retainedCoverageSymbols.insert(method);
      if (targetSubroutine.getIsVirtual().value_or(false)) {
        sim::set<sim::metadata::ClassSlot>(
            call, builder.getI64IntegerAttr(
                      virtualMethodSlots.lookup(targetSubroutine)));
        sim::set<sim::metadata::ClassSignature>(
            call, builder.getI64IntegerAttr(
                      virtualMethodSignatures.lookup(targetSubroutine)));
      }
    }
  } else if (auto targetSubroutine =
                 dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
             targetSubroutine && getOwningClass(targetSubroutine) &&
             targetSubroutine.getIsStatic().value_or(false) &&
             call.getHasThisClass()) {
    sim::mark<sim::metadata::StaticClassReceiver>(call);
  }
  bool dpiTarget = false;
  if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
      subroutine && subroutine.getIsDpiImport().value_or(false)) {
    dpiTarget = true;
    StringAttr cIdentifier = subroutine.getDpiCIdentifierAttr();
    dpi::set<dpi::ImportId>(call, builder.getI32IntegerAttr(
                                      getStableDPIID(cIdentifier.getValue())));
    dpi::set<dpi::CIdentifier>(call, cIdentifier);
    dpi::set<dpi::ScopeId>(
        call, builder.getI64IntegerAttr(scopes.lookupDPIScope(targetSource)));
    if (subroutine.getIsPure().value_or(false))
      dpi::mark<dpi::Pure>(call);
    if (subroutine.getIsDpiContext().value_or(false))
      dpi::mark<dpi::Context>(call);
    if (subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task)
      dpi::mark<dpi::Task>(call);
  }
  if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
      subroutine && !subroutine.getIsDpiImport().value_or(false) &&
      subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task)
    sim::mark<sim::metadata::IsTask>(call);
  sim::set<sim::metadata::CalleeCaptures>(
      call, calleeCaptureAttributes(targetSource));
  sim::set<sim::metadata::CalleeReadCaptures>(
      call, readCaptureAttributes(targetSource));
  // A virtual interface may select any of several functions: what one of them
  // reads itself stays a read.
  SmallVector<Operation *> readers{targetSource};
  for (const PreparedVirtualInterfaceCallee *record : virtualTargets)
    if (record->source != targetSource)
      readers.push_back(record->source);
  llvm::SetVector<Attribute> methodReads;
  for (Operation *reader : readers)
    if (auto found = preparedCaptures.methodReads.find(reader);
        found != preparedCaptures.methodReads.end())
      methodReads.insert_range(sortedPaths(found->second));
  for (Operation *reader : readers) {
    auto found = preparedCaptures.methodReads.find(reader);
    auto ownRead = [&](Attribute path) {
      StringRef name = cast<StringAttr>(path).getValue();
      bool onlyMethods = found != preparedCaptures.methodReads.end() &&
                         found->second.contains(name);
      return !onlyMethods && preparedCaptures.reads(reader, name);
    };
    methodReads.remove_if(ownRead);
  }
  // The function can also read a package or module variable independently
  // of its virtual receiver. Exclude only reads of instance members (25.9).
  for (const auto *record : virtualTargets) {
    auto owner = getInterfaceMemberOwner(record->dispatchSource);
    if (!owner)
      continue;
    StringRef instance = getHierarchyName(owner);
    for (Attribute path : readCaptureAttributes(record->source))
      if (isInstancePath(cast<StringAttr>(path).getValue(), instance))
        methodReads.insert(path);
  }
  if (!methodReads.empty())
    sim::set<sim::metadata::CalleeMethodReads>(
        call, builder.getArrayAttr(methodReads.getArrayRef()));
  freezeReadWindows(builder, call, readers, preparedCaptures);
  // Which of them the handle selects is known only when the call runs.
  setCalleeWriteContract(call, readers);
  // Most callees read no dynamic array; an absent list is empty.
  if (ArrayAttr containers = containerReadCaptureAttributes(targetSource);
      !containers.empty())
    sim::set<sim::metadata::CalleeContainerReadCaptures>(call, containers);
  if (ArrayAttr reads =
          virtualInterfaceMembers(preparedCaptures.virtualInterfaceReadMembers,
                                  virtualInterfaceReadCache, targetSource))
    sim::set<sim::metadata::CalleeVirtualInterfaceReads>(call, reads);
  if (!virtualTargets.empty()) {
    SmallVector<Attribute> candidates;
    for (const PreparedVirtualInterfaceCallee *record : virtualTargets) {
      Operation *candidate = record->source;
      candidates.push_back(sim::VirtualInterfaceCalleeAttr::get(
          context,
          preparedUnits.declarations.lookup(record->dispatchSource)
              .getScopeId(),
          FlatSymbolRefAttr::get(context, directCalleeNames.lookup(candidate)),
          calleeCaptureAttributes(candidate), readCaptureAttributes(candidate),
          writtenCaptureAttributes(candidate)));
    }
    sim::set<sim::metadata::VirtualInterfaceCallees>(
        call, builder.getArrayAttr(candidates));
  }
  SmallVector<Attribute> formals;
  for (Operation *targetChild : getChildren(targetSource)) {
    auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(targetChild);
    if (!formal)
      continue;
    FailureOr<Type> formalType = getNormalizedSemanticType(formal);
    if (failed(formalType)) {
      invalid = true;
      continue;
    }
    std::optional<Type> semanticType = formal.getSemanticType();
    Type dpiSemanticType;
    if (dpiTarget && semanticType) {
      // Validate the C ABI here; unit lowering derives it from the type.
      if (failed(getDPIABIKind(*semanticType, getSemanticLocation(formal)))) {
        invalid = true;
        continue;
      }
      dpiSemanticType = *semanticType;
    }
    formals.push_back(sim::CalleeFormalAttr::get(
        context, getFormalDirection(formal.getDirection()), *formalType,
        semanticType && isSignedSemanticType(*semanticType),
        formal.getDirection() == semantic::SVArgumentDirection::Ref &&
            indirectRefTasks.contains(targetSource),
        isStaticFormal(formal), dpiSemanticType));
  }
  sim::set<sim::metadata::CalleeFormals>(call, builder.getArrayAttr(formals));
}

FlatSymbolRefAttr
DesignPreparation::constructorSymbolFor(semantic::SVClassTypeOp classType) {
  if (FlatSymbolRefAttr implicit = implicitConstructorSymbols.lookup(classType))
    return implicit;
  semantic::SVSubroutineSymbolOp method = constructorSourceFor(classType);
  auto found =
      method ? directCalleeNames.find(method) : directCalleeNames.end();
  return found == directCalleeNames.end()
             ? FlatSymbolRefAttr{}
             : FlatSymbolRefAttr::get(context, found->second);
}

Operation *DesignPreparation::constructorCaptureSourceFor(
    semantic::SVClassTypeOp classType) {
  if (semantic::SVSubroutineSymbolOp method = constructorSourceFor(classType))
    return method;
  return implicitConstructorSymbols.count(classType) ? classType.getOperation()
                                                     : nullptr;
}

} // namespace talos::simlowering
