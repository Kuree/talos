//===- PruneAssignedContainers.cpp - Copies that need no comparison -------===//

#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "llvm/ADT/SmallPtrSet.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMPRUNEASSIGNEDCONTAINERSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {
/// A container handle occupies a half-open bit range [low, end) within a
/// design storage root, or a local automatic allocation, or an unknown ref.
struct StorageLocation {
  enum class Kind { Unknown, Local, Range } kind = Kind::Unknown;
  uint64_t descriptor = 0;
  uint64_t low = 0;
  uint64_t end = 0;
};

static bool containsRealLeaf(Type type) {
  if (isa<FloatType>(type))
    return true;
  if (Type nested = sim::getContainerElement(type))
    return !isa<FloatType>(nested) && containsRealLeaf(nested);
  if (isa<sim::PackedArrayType, sim::UnpackedArrayType>(type))
    return sim::getAggregateNumElements(type) &&
           containsRealLeaf(sim::getAggregateElementType(type, 0));
  if (!sim::isAggregateType(type))
    return false;
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (containsRealLeaf(sim::getAggregateElementType(type, index)))
      return true;
  return false;
}

class ContainerLocations {
public:
  explicit ContainerLocations(sim::SimDesignOp design) : design(design) {}

  StorageLocation lookupStorage(Value ref) {
    auto fn =
        dyn_cast_or_null<sim::SimFuncOp>(ref.getParentRegion()->getParentOp());
    if (!fn)
      return {};
    const auto &handles = getHandles(fn);
    auto fact = handles.facts.lookup(ref);
    if (fact.resource == schedule::ComputeResourceKind::Local)
      return {StorageLocation::Kind::Local};
    if (fact.resource != schedule::ComputeResourceKind::Storage ||
        !fact.descriptor)
      return {};
    if (!handles.certificates.lookup(ref).projectedRoot &&
        !verifiedCapture(fn, *fact.descriptor))
      return {};
    uint64_t low = 0;
    uint64_t end = fact.rootWidth ? fact.rootWidth : UINT64_MAX;
    if (fact.width && fact.low <= fact.rootWidth &&
        fact.width <= fact.rootWidth - fact.low) {
      low = fact.low;
      end = fact.low + fact.width;
    }
    return {StorageLocation::Kind::Range, *fact.descriptor, low, end};
  }

private:
  const analysis::HandleDataflowResult &getHandles(sim::SimFuncOp fn) {
    auto [it, inserted] = results.try_emplace(fn);
    if (inserted)
      it->second = analysis::HandleDataflowAnalysis(fn).analyze(fn);
    return it->second;
  }

  void ensureIndexed() {
    if (usersBuilt)
      return;
    usersBuilt = true;
    SymbolTableCollection tables;
    indexed = succeeded(users.build(tables, design));
  }

  // A capture descriptor alone cannot prove the identity of the storage.
  // Every entry that can supply this root must agree with the actual
  // projection at every call or spawn.
  bool verifiedCapture(sim::SimFuncOp fn, uint64_t id) {
    ensureIndexed();
    if (!indexed || !fn.isPrivate() || users.getUsers(fn).empty() ||
        dpi::has<dpi::Export>(fn) || dpi::has<dpi::ExportBody>(fn))
      return false;
    auto [it, inserted] = unverified.try_emplace(fn);
    if (inserted)
      for (BlockArgument arg : fn.getArguments()) {
        if (!isa<sim::RefType>(arg.getType()))
          continue;
        auto formal = getHandles(fn).facts.lookup(arg);
        if (!formal.descriptor)
          continue;
        for (Operation *site : users.getUsers(fn)) {
          auto caller = site->getParentOfType<sim::SimFuncOp>();
          unsigned index = arg.getArgNumber();
          if (!caller ||
              !isa<sim::SimSpawnOp, sim::SimCallOp, sim::SimTaskCallOp>(site) ||
              index >= site->getNumOperands()) {
            it->second.insert(*formal.descriptor);
            break;
          }
          Value actual = site->getOperand(index);
          const auto &bindings = getHandles(caller);
          if (!bindings.certificates.lookup(actual).projected ||
              !(bindings.facts.lookup(actual) == formal)) {
            it->second.insert(*formal.descriptor);
            break;
          }
        }
      }
    return !it->second.contains(id);
  }

  sim::SimDesignOp design;
  analysis::SymbolUsers users;
  bool usersBuilt = false;
  bool indexed = false;
  DenseMap<Operation *, analysis::HandleDataflowResult> results;
  DenseMap<Operation *, DenseSet<uint64_t>> unverified;
};

class TalosSimPruneAssignedContainersPass final
    : public impl::TalosSimPruneAssignedContainersPassBase<
          TalosSimPruneAssignedContainersPass> {
public:
  void runOnOperation() override {
    struct Watched {
      DenseMap<uint64_t, SmallVector<std::pair<uint64_t, uint64_t>, 2>> storage;
      DenseSet<FlatSymbolRefAttr> fields;
      bool unknownStorage = false;
      bool unknownField = false;
    };
    DenseMap<Type, Watched> assigned;
    SmallVector<sim::SimContainerCloneOp> copies;
    SmallVector<sim::SimManagedWatchOp> watches;
    SmallVector<Value> owners;
    getOperation().walk([&](Operation *op) {
      if (auto watch = dyn_cast<sim::SimManagedWatchOp>(op);
          watch && (watch.getKind() == sim::ManagedWatchKind::ContainerSize ||
                    watch.getKind() == sim::ManagedWatchKind::Field))
        watches.push_back(watch);
      else if (auto wait = dyn_cast<sim::SimSuspendChangeOp>(op))
        owners.push_back(wait.getWatched());
      else if (auto wait = dyn_cast<sim::SimSuspendAnyOp>(op))
        llvm::append_range(owners, wait.getWatched());
      else if (auto bind = dyn_cast<sim::SimObserverBindOp>(op))
        llvm::append_range(owners, bind.getDependencies());
      else if (auto copy = dyn_cast<sim::SimContainerCloneOp>(op);
               copy && copy.getCurrent()) {
        copies.push_back(copy);
        assigned.try_emplace(copy.getType());
      }
    });

    if (copies.empty())
      return;

    // An unknown watch can observe any location of its kind. Design storage
    // and class properties live in disjoint address spaces, so a watch on one
    // cannot observe an assignment to the other (IEEE 1800-2023 9.4.2).
    std::optional<ContainerLocations> locations;
    auto getLocations = [&]() -> ContainerLocations & {
      if (!locations)
        locations.emplace(getOperation());
      return *locations;
    };

    auto recordContainerWatch = [&](Value value, Watched &watched) {
      SmallVector<Value, 4> worklist{value};
      SmallPtrSet<Value, 8> visited{value};
      while (!worklist.empty()) {
        if (watched.unknownStorage && watched.unknownField)
          return;
        Value current = worklist.pop_back_val();
        if (current.getDefiningOp<sim::SimManagedNullOp>())
          continue;
        if (auto arg = dyn_cast<BlockArgument>(current)) {
          Block *block = arg.getOwner();
          if (block->isEntryBlock()) {
            watched.unknownStorage = watched.unknownField = true;
            return;
          }
          for (Block *pred : block->getPredecessors()) {
            auto branch = dyn_cast<BranchOpInterface>(pred->getTerminator());
            if (!branch) {
              watched.unknownStorage = watched.unknownField = true;
              return;
            }
            for (unsigned i = 0, e = branch->getNumSuccessors(); i != e; ++i) {
              if (branch->getSuccessor(i) != block)
                continue;
              auto operands = branch.getSuccessorOperands(i);
              if (arg.getArgNumber() >= operands.size()) {
                watched.unknownStorage = watched.unknownField = true;
                return;
              }
              Value incoming = operands[arg.getArgNumber()];
              if (visited.insert(incoming).second)
                worklist.push_back(incoming);
            }
          }
          continue;
        }
        Operation *def = current.getDefiningOp();
        if (isa<sim::SimAggregateExtractOp, sim::SimArrayDynExtractOp,
                sim::SimUnionExtractOp>(def)) {
          Value aggregate = def->getOperand(0);
          if (visited.insert(aggregate).second)
            worklist.push_back(aggregate);
          continue;
        }
        if (auto load = dyn_cast<sim::SimRefLoadOp>(def)) {
          if (watched.unknownStorage)
            continue;
          StorageLocation loc =
              getLocations().lookupStorage(load.getReference());
          if (loc.kind == StorageLocation::Kind::Range) {
            watched.storage[loc.descriptor].push_back({loc.low, loc.end});
          } else if (loc.kind == StorageLocation::Kind::Local) {
            watched.unknownStorage = watched.unknownField = true;
            return;
          } else {
            watched.unknownStorage = true;
          }
          continue;
        }
        if (auto load = dyn_cast<sim::SimManagedLoadOp>(def)) {
          if (auto field =
                  load.getReference().getDefiningOp<sim::SimClassFieldRefOp>())
            watched.fields.insert(field.getFieldAttr());
          else
            watched.unknownField = true;
          continue;
        }
        if (auto load = dyn_cast<sim::SimManagedElementLoadOp>(def)) {
          if (auto field =
                  load.getReference().getDefiningOp<sim::SimClassFieldRefOp>())
            watched.fields.insert(field.getFieldAttr());
          else
            watched.unknownField = true;
          continue;
        }
        watched.unknownStorage = watched.unknownField = true;
        return;
      }
    };

    for (sim::SimManagedWatchOp watch : watches) {
      if (watch.getKind() == sim::ManagedWatchKind::Field) {
        auto refType = dyn_cast<sim::ManagedRefType>(watch.getInput().getType());
        if (!refType)
          continue;
        auto it = assigned.find(refType.getElementType());
        if (it == assigned.end() || it->second.unknownField)
          continue;
        if (auto field =
                watch.getInput().getDefiningOp<sim::SimClassFieldRefOp>())
          it->second.fields.insert(field.getFieldAttr());
        else
          it->second.unknownField = true;
        continue;
      }
      auto it = assigned.find(watch.getInput().getType());
      if (it == assigned.end() ||
          (it->second.unknownStorage && it->second.unknownField))
        continue;
      recordContainerWatch(watch.getInput(), it->second);
    }

    // A change of an array held inside a variable also wakes a wait on
    // the variable itself. Preserve the comparison for the same locations
    // as for a watch on the container (9.4.2, 9.4.2.2).
    for (Value owner : owners) {
      auto ref = dyn_cast<sim::RefType>(owner.getType());
      auto arg = dyn_cast<sim::ArgumentRefType>(owner.getType());
      if (!ref && !arg)
        continue;
      auto visit = [&](auto &&self, Type type) -> void {
        if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
          return self(self, array.getElementType());
        if (isa<sim::UnpackedStructType, sim::UnpackedUnionType>(type)) {
          for (unsigned i = 0, n = sim::getAggregateNumElements(type); i < n;
               ++i)
            self(self, sim::getAggregateElementType(type, i));
          return;
        }
        auto it = assigned.find(type);
        if (it == assigned.end())
          return;
        Watched &watched = it->second;
        if (arg) {
          watched.unknownStorage = watched.unknownField = true;
          return;
        }
        StorageLocation loc = getLocations().lookupStorage(owner);
        if (loc.kind == StorageLocation::Kind::Range)
          watched.storage[loc.descriptor].push_back({loc.low, loc.end});
        else if (loc.kind == StorageLocation::Kind::Unknown)
          watched.unknownStorage = true;
      };
      visit(visit, ref ? ref.getElementType() : arg.getElementType());
    }

    auto overlaps = [](uint64_t aLow, uint64_t aEnd, uint64_t bLow,
                       uint64_t bEnd) { return aLow < bEnd && bLow < aEnd; };

    // Remove copies whose destination is watched; the remaining ones drop
    // their comparison operand and dead destination load.
    llvm::erase_if(copies, [&](sim::SimContainerCloneOp copy) {
      // An aggregate with real leaves that has no equality plan cannot safely
      // suppress notifications for NaN elements (IEEE 1800-2023 6.12, 9.4.2).
      Type element = sim::getContainerElement(copy.getType());
      if (element && !isa<FloatType>(element) && containsRealLeaf(element) &&
          !sim::getArrayUniqueKeyPlan(element))
        return false;

      const Watched &watched = assigned.find(copy.getType())->second;
      Value current = copy.getCurrent();
      if (auto load = current.getDefiningOp<sim::SimRefLoadOp>()) {
        if (watched.unknownStorage)
          return true;
        if (watched.storage.empty())
          return false;
        StorageLocation loc = getLocations().lookupStorage(load.getReference());
        if (loc.kind != StorageLocation::Kind::Range)
          return true;
        auto it = watched.storage.find(loc.descriptor);
        if (it == watched.storage.end())
          return false;
        return llvm::any_of(it->second, [&](auto range) {
          return overlaps(loc.low, loc.end, range.first, range.second);
        });
      }
      if (auto load = current.getDefiningOp<sim::SimManagedLoadOp>()) {
        if (watched.unknownField)
          return true;
        if (watched.fields.empty())
          return false;
        auto field =
            load.getReference().getDefiningOp<sim::SimClassFieldRefOp>();
        return !field || watched.fields.contains(field.getFieldAttr());
      }
      return watched.unknownStorage || watched.unknownField ||
             !watched.storage.empty() || !watched.fields.empty();
    });

    for (sim::SimContainerCloneOp copy : copies) {
      Operation *load = copy.getCurrent().getDefiningOp();
      copy.getCurrentMutable().clear();
      // The variable takes over an array that nothing else uses.
      if (copy.getOwned() && copy.getInput().getType() == copy.getType()) {
        copy.getResult().replaceAllUsesWith(copy.getInput());
        copy->erase();
      }
      if (isa_and_nonnull<sim::SimRefLoadOp, sim::SimManagedLoadOp>(load) &&
          load->use_empty())
        load->erase();
    }
  }
};
} // namespace
} // namespace talos
