//===- PrivateArgumentCopies.cpp - Calls that must not write --------------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Transforms/Passes.h"

#include "mlir/Pass/PassManager.h"
#include "mlir/Transforms/Passes.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMPRIVATEARGUMENTCOPIESPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

/// Whether a call of `function` stores in the static variables of its
/// arguments.
bool storesArguments(sim::SimFuncOp function) {
  return sim::has<sim::metadata::StaticArguments>(function) &&
         function
             .walk([](Operation *op) {
               return sim::writesStaticArgument(op) ? WalkResult::interrupt()
                                                    : WalkResult::advance();
             })
             .wasInterrupted();
}

/// The code that a function can run before it returns.
class CallGraph {
public:
  CallGraph(sim::SimDesignOp design, SymbolTable &table,
            llvm::function_ref<analysis::ClassDispatchAnalysis &()> dispatch)
      : table(table), dispatch(dispatch) {
    for (auto function : design.getOps<sim::SimFuncOp>())
      if (dpi::has<dpi::Export>(function))
        exports.push_back(function);
  }

  sim::SimFuncOp getDirectCallee(Operation *op) {
    if (!isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassDirectCallOp>(op))
      return {};
    auto callee = op->getAttrOfType<FlatSymbolRefAttr>("callee");
    return callee ? table.lookup<sim::SimFuncOp>(callee.getAttr())
                  : sim::SimFuncOp{};
  }

  template <typename VirtualCallOp>
  SmallVector<sim::SimFuncOp> getTargets(VirtualCallOp call) {
    analysis::ClassDispatchAnalysis &classes = dispatch();
    auto type = cast<sim::ClassHandleType>(call.getReceiver().getType());
    constexpr bool isTask =
        std::is_same_v<VirtualCallOp, sim::SimClassVirtualTaskCallOp>;
    SmallVector<sim::SimFuncOp> targets;
    for (auto method : classes.compatibleImplementations(
             classes.lookup(type), call.getSlot(), call.getSignatureId(),
             isTask))
      if (auto target =
              table.lookup<sim::SimFuncOp>(*method.getImplementation()))
        targets.push_back(target);
    return targets;
  }

  /// Calls `visit` for each function or task that `op` can run. Explicit
  /// samples, constructors and the methods and constraint functions of a
  /// randomization are calls like any other. A process that the function starts
  /// runs later.
  void forEachCallee(Operation *op,
                     llvm::function_ref<void(sim::SimFuncOp)> visit) {
    if (sim::SimFuncOp callee = getDirectCallee(op))
      return visit(callee);
    if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
      for (sim::SimFuncOp target : getTargets(call))
        visit(target);
    } else if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op)) {
      for (sim::SimFuncOp target : getTargets(call))
        visit(target);
    } else if (auto call = dyn_cast<sim::SimDPICallOp>(op)) {
      // Foreign code can call each exported function (35.5.3).
      if (!call.getIsPure())
        for (sim::SimFuncOp function : exports)
          visit(function);
    } else if (auto binding = dyn_cast<sim::SimObserverBindOp>(op)) {
      // The event of a covergroup runs its evaluators later.
      if (!llvm::all_of(binding->getUsers(), [](Operation *user) {
            return isa<sim::SimCovergroupBlockEventRegisterOp,
                       sim::SimCovergroupClockEventRegisterOp>(user);
          }))
        if (auto evaluator =
                table.lookup<sim::SimFuncOp>(binding.getEvaluator()))
          visit(evaluator);
    }
  }

private:
  SymbolTable &table;
  llvm::function_ref<analysis::ClassDispatchAnalysis &()> dispatch;
  SmallVector<sim::SimFuncOp> exports;
};

/// Calls `visit` for each reference of `function` to a variable of the design.
void forEachVariable(sim::SimFuncOp function,
                     llvm::function_ref<void(uint64_t, Value)> visit) {
  for (unsigned index = 0; index < function.getNumArguments(); ++index)
    if (auto id = sim::getCapturedDescriptor(function, index))
      visit(*id, function.isExternal() ? Value{} : function.getArgument(index));
  function.walk([&](sim::SimContextStorageOp storage) {
    visit(storage.getId(), storage.getResult());
  });
}

StringRef getFunctionName(sim::SimFuncOp function) {
  if (auto name = sim::get<sim::metadata::HierarchicalName>(function))
    return name.getValue();
  return function.getSymName();
}

class TalosSimPrivateArgumentCopiesPass final
    : public impl::TalosSimPrivateArgumentCopiesPassBase<
          TalosSimPrivateArgumentCopiesPass> {
  void runOnOperation() override {
    auto functions = getOperation().getOps<sim::SimFuncOp>();
    // Check final assertion tasks before inlining or dead store elimination
    // can hide a write in a task body (IEEE 1800-2023 16.4, 4.4.2.9).
    SymbolTableCollection symbols;
    for (sim::SimFuncOp function : functions)
      if (function.getHomeRegion() == sim::EventRegion::Postponed &&
          function.walk([](Operation *op) {
            return isa<sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp>(op)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          }).wasInterrupted() &&
          failed(function.verifySymbolUses(symbols)))
        return signalPassFailure();
    if (llvm::none_of(functions, [](sim::SimFuncOp function) {
          return sim::has<sim::metadata::StaticArguments>(function);
        }))
      return;
    SymbolTable table(getOperation());
    auto dispatch = [&]() -> analysis::ClassDispatchAnalysis & {
      return getAnalysis<analysis::ClassDispatchAnalysis>();
    };
    CallGraph calls(getOperation(), table, dispatch);
    if (failed(createCopies(calls, table, getReadOnlyRoots(table))))
      return signalPassFailure();
    // From here on each store is one like any other, which the verifier refuses
    // where nothing may be written.
    for (sim::SimFuncOp function : functions)
      sim::remove<sim::metadata::StaticArguments>(function);
  }

  /// The functions that must not write: what runs in the Postponed region and
  /// the delay evaluators of nets.
  DenseSet<Operation *> getReadOnlyRoots(SymbolTable &table) {
    DenseSet<Operation *> roots;
    for (auto function : getOperation().getOps<sim::SimFuncOp>()) {
      sim::EntryKind kind = function.getEntryKind();
      bool subroutine =
          kind == sim::EntryKind::Function || kind == sim::EntryKind::Task;
      if (!subroutine &&
          function.getHomeRegion() == sim::EventRegion::Postponed)
        roots.insert(function);
      // A $monitor displays at the end of a time slot, whenever it computes
      // what it displays (IEEE 1800-2023 21.2.3).
      bool monitor = false;
      function.walk([&](Operation *op) {
        monitor |= isa<sim::SimMonitorCurrentOp>(op);
        if (auto attach = dyn_cast<sim::SimNetAttachDelayEvaluatorOp>(op))
          roots.insert(table.lookup(attach.getEvaluator()));
      });
      if (monitor) {
        roots.insert(function);
        function.walk([&](sim::SimObserverBindOp binding) {
          roots.insert(table.lookup(binding.getEvaluator()));
        });
      }
    }
    return roots;
  }

  LogicalResult createCopies(CallGraph &calls, SymbolTable &table,
                             const DenseSet<Operation *> &readOnlyRoots) {
    // The functions that store an argument in its static variable, themselves
    // or in a function they call.
    SmallVector<Operation *> pending;
    llvm::MapVector<Operation *, SmallVector<Operation *>> callers;
    for (auto function : getOperation().getOps<sim::SimFuncOp>())
      if (storesArguments(function))
        pending.push_back(function);
    if (pending.empty())
      return success();

    // The functions that name each variable.
    DenseMap<uint64_t, llvm::SmallSetVector<Operation *, 2>> users;
    // Where a force or a procedural continuous assignment holds a variable, or
    // one that is not known.
    DenseMap<uint64_t, Operation *> overrides;
    Operation *unknownOverride = nullptr;
    for (auto function : getOperation().getOps<sim::SimFuncOp>()) {
      if (function.getEntryKind() == sim::EntryKind::Function ||
          function.getEntryKind() == sim::EntryKind::Task)
        forEachVariable(
            function, [&](uint64_t id, Value) { users[id].insert(function); });
      function.walk([&](Operation *op) {
        calls.forEachCallee(op, [&](sim::SimFuncOp callee) {
          callers[callee].push_back(function);
        });
        if (isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp>(op)) {
          Value target = op->getOperand(0);
          if (!isa<sim::RefType>(target.getType()))
            return;
          if (auto id = sim::getNamedDescriptor(target))
            overrides.try_emplace(*id, op);
          else
            unknownOverride = op;
        }
      });
    }
    DenseSet<Operation *> storing;
    while (!pending.empty()) {
      Operation *function = pending.pop_back_val();
      if (!storing.insert(function).second)
        continue;
      if (auto found = callers.find(function); found != callers.end())
        llvm::append_range(pending, found->second);
    }

    DenseMap<Operation *, sim::SimFuncOp> copies;
    DenseMap<uint64_t, sim::SimCodeUnitDeclOp> declarations;
    uint64_t nextID = 1;
    SmallVector<sim::SimFuncOp> work, created;
    for (auto function : getOperation().getOps<sim::SimFuncOp>())
      if (readOnlyRoots.contains(function) && storing.contains(function))
        work.push_back(function);
    if (work.empty())
      return success();
    for (auto decl : getOperation().getOps<sim::SimCodeUnitDeclOp>())
      declarations[decl.getId()] = decl;

    auto copyFunction = [&](sim::SimFuncOp function) {
      OpBuilder builder(function);
      auto copy = cast<sim::SimFuncOp>(function->clone());
      copy.setSymName((function.getSymName() + ".__private").str());
      copy.setVisibility(SymbolTable::Visibility::Private);
      table.insert(copy, std::next(function->getIterator()));
      sim::remove<sim::metadata::Bindings>(copy);
      if (auto id = function.getCodeUnitId())
        if (auto declaration = declarations.lookup(*id)) {
          while (declarations.contains(nextID))
            ++nextID;
          copy.setCodeUnitIdAttr(builder.getI64IntegerAttr(nextID));
          sim::SimCodeUnitDeclOp::create(
              builder, function.getLoc(), nextID++, declaration.getScopeId(),
              function.getEntryKind(), declaration.getHierarchicalName(),
              builder.getStringAttr("subroutine with private arguments"),
              builder.getUnitAttr());
        }
      created.push_back(copy);
      return copy;
    };
    bool invalid = false;
    while (!work.empty()) {
      sim::SimFuncOp caller = work.pop_back_val();
      caller.walk([&](Operation *op) {
        auto checkVirtual = [&](auto call) {
          // The object selects the method, so the call can't name a copy.
          for (sim::SimFuncOp target : calls.getTargets(call))
            if (storing.contains(target)) {
              op->emitError("a virtual method that calls a static subroutine, "
                            "whose argument other code uses, can't be called "
                            "where nothing may be written");
              invalid = true;
              return;
            }
        };
        if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op))
          return checkVirtual(call);
        if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op))
          return checkVirtual(call);
        sim::SimFuncOp callee = calls.getDirectCallee(op);
        if (!callee || !storing.contains(callee))
          return;
        auto [entry, inserted] = copies.try_emplace(callee);
        if (inserted) {
          sim::SimFuncOp copy = copyFunction(callee);
          entry->second = copy;
          if (std::optional<Conflict> conflict = makePrivate(
                  callee, copy, users, overrides, unknownOverride)) {
            auto diagnostic = op->emitError("the static ")
                              << (callee.getEntryKind() == sim::EntryKind::Task
                                      ? "task '"
                                      : "function '")
                              << getFunctionName(callee)
                              << "' can't be called where nothing may be "
                                 "written, because ";
            if (conflict->override) {
              diagnostic << "a force or a procedural continuous assignment ";
              diagnostic << (conflict->override == unknownOverride
                                 ? "may hold its argument"
                                 : "holds its argument");
            } else {
              diagnostic << "code that it calls uses its argument";
            }
            diagnostic << " '" << getVariableName(conflict->variable) << "'";
            if (conflict->override)
              diagnostic.attachNote(conflict->override->getLoc())
                  << "the variable is overridden here";
            invalid = true;
          }
          work.push_back(copy);
        }
        // The call site declaration still names the source subroutine.
        sim::remove<sim::metadata::VpiCallSite>(op);
        op->setAttr("callee", FlatSymbolRefAttr::get(entry->second));
      });
    }
    if (invalid)
      return failure();
    // The new variables are locals like any other of the function.
    OpPassManager cleanup(sim::SimFuncOp::getOperationName());
    cleanup.addPass(createMem2Reg());
    cleanup.addPass(createTalosCanonicalizePass());
    for (sim::SimFuncOp copy : created)
      if (failed(runPipeline(cleanup, copy)))
        return failure();
    return success();
  }

  StringRef getVariableName(uint64_t id) {
    for (auto variable : getOperation().getOps<sim::SimStorageDeclOp>())
      if (variable.getId() == id)
        if (auto name = variable.getHierarchicalName())
          return *name;
    return "";
  }

  /// Why the static variable of an argument can't be replaced: the operation
  /// that overrides it, or null for code that runs during the call.
  struct Conflict {
    uint64_t variable;
    Operation *override;
  };

  /// Creates the local variable that takes the place of `storages`, the names
  /// of one static variable in `function`.
  static Value createLocal(sim::SimFuncOp function,
                           MutableArrayRef<sim::SimContextStorageOp> storages) {
    auto type = cast<sim::RefType>(storages.front().getType());
    Location location = storages.front().getLoc();
    Block &entry = function.getBody().front();
    // The first use of an input or inout is the store of the call's value.
    Operation *first = nullptr;
    for (sim::SimContextStorageOp storage : storages)
      for (Operation *user : storage->getUsers())
        if (Operation *inEntry = entry.findAncestorOpInBlock(*user);
            inEntry && (!first || inEntry->isBeforeInBlock(first)))
          first = inEntry;
    if (auto store = dyn_cast_or_null<sim::SimRefStoreOp>(first);
        store &&
        llvm::is_contained(
            storages,
            store.getReference().getDefiningOp<sim::SimContextStorageOp>())) {
      OpBuilder builder(store);
      Value local = sim::SimRefAllocOp::create(builder, store.getLoc(), type,
                                               store.getValue());
      store.erase();
      return local;
    }
    // Until the function assigns it, an output has the value that the last call
    // left (6.21).
    auto builder = OpBuilder::atBlockBegin(&entry);
    Value variable = sim::SimContextStorageOp::create(builder, location, type,
                                                      function.getArgument(0),
                                                      storages.front().getId());
    Value retained = sim::SimRefLoadOp::create(builder, location,
                                               type.getElementType(), variable);
    Value value = sim::cloneSequentialValue(builder, location, retained);
    return sim::SimRefAllocOp::create(builder, location, type, value);
  }

  /// Replaces the static variables of the arguments of `copy`, a clone of
  /// `function`, by local ones, unless code that runs during the call may use
  /// one of them.
  static std::optional<Conflict> makePrivate(
      sim::SimFuncOp function, sim::SimFuncOp copy,
      const DenseMap<uint64_t, llvm::SmallSetVector<Operation *, 2>> &users,
      const DenseMap<uint64_t, Operation *> &overrides,
      Operation *unknownOverride) {
    auto arguments = sim::get<sim::metadata::StaticArguments>(copy);
    if (!arguments)
      return std::nullopt;
    llvm::MapVector<uint64_t, SmallVector<sim::SimContextStorageOp>> names;
    for (int64_t id : arguments.asArrayRef())
      (void)names[id];
    // Whatever is no plain operation of the function may run other code.
    bool runsOtherCode = false;
    copy.walk([&](Operation *op) {
      if (auto storage = dyn_cast<sim::SimContextStorageOp>(op))
        if (auto found = names.find(storage.getId()); found != names.end())
          found->second.push_back(storage);
      runsOtherCode |=
          isa<CallOpInterface, sim::SimCallOp, sim::SimTaskCallOp,
              sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
              sim::SimClassVirtualTaskCallOp, sim::SimDPICallOp>(op);
    });
    for (unsigned index = 0; index < copy.getNumArguments(); ++index)
      if (auto id = sim::getCapturedDescriptor(copy, index);
          id && names.contains(*id))
        return Conflict{*id, nullptr};
    for (auto &[id, storages] : names) {
      if (storages.empty())
        continue;
      auto named = users.find(id);
      bool usedElsewhere = named != users.end() &&
                           llvm::any_of(named->second, [&](Operation *user) {
                             return user != function;
                           });
      if (Operation * override = overrides.lookup(id))
        return Conflict{id, override};
      if (unknownOverride || (runsOtherCode && usedElsewhere))
        return Conflict{id, unknownOverride};
      for (sim::SimContextStorageOp storage : storages)
        if (storage.getType() != storages.front().getType())
          return Conflict{id, nullptr};
      Value local = createLocal(copy, storages);
      for (sim::SimContextStorageOp storage : storages) {
        storage.getResult().replaceAllUsesWith(local);
        storage.erase();
      }
    }
    return std::nullopt;
  }
};
} // namespace
} // namespace talos
