//===- NativeWriteFootprints.cpp - Check generated write footprints -------===//
//
// While the runtime keeps its canonical copy of design state apart from the
// generated planes (after a VPI observation lease or mutation), it refreshes
// that copy from the planes after generated code runs and copies only the
// static roots that code declares as written: an actor's WRITE rows in the
// static actor-root table, once the actor's scope record says the rows are
// complete, and the NBA roots for the schedule's NBA commit. The schedule's
// binder and promotion hooks write no state. Any other generated entry, the
// coordinator included, has an open footprint and is copied whole. A plane
// byte generated code stores outside its declared footprint would stay stale
// in the copy that VPI and the runtime read, yet vpi_get_value "shall
// retrieve the simulation value" of an object (IEEE 1800-2023 38.15,
// lrm-2023.txt:71845).
//
// The check runs while every plane write is still a typed state operation,
// over the tables the runtime reads: the static root registrations, the
// actor-root table, the spawn plans that bind actor slots to their entries
// and the schedule plan. Each owner's call closure, through direct calls,
// function addresses and closed indirect call sets, may store only into the
// containers of the roots it declares. Bytes no root owns are padding no
// reader observes.
//
//===----------------------------------------------------------------------===//

#include "NativeStateAccess.h"
#include "SimulationAOTPlanning.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/NativeStateLayoutAnalysis.h"
#include "talos/Conversion/Passes.h"
#include "talos/Dialect/Native/NativeRuntimeEntries.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <functional>
#include <map>

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_VERIFYNATIVEWRITEFOOTPRINTSPASS
#include "talos/Conversion/Passes.h.inc"

namespace detail {
namespace {

/// A static root's allocation in a state plane: its first byte, the byte
/// after its container (padding included) and its registration ID.
struct RootBytes {
  uint64_t begin;
  uint64_t end;
  uint32_t id;
};

/// The value an initializer's aggregate holds at `path`, through the
/// llvm.insertvalue chain that builds it.
Value aggregateField(Value aggregate, ArrayRef<int64_t> path) {
  while (aggregate && !path.empty()) {
    auto insert = aggregate.getDefiningOp<LLVM::InsertValueOp>();
    if (!insert)
      return {};
    ArrayRef<int64_t> position = insert.getPosition();
    size_t shared = std::min(position.size(), path.size());
    if (position.take_front(shared) != path.take_front(shared)) {
      aggregate = insert.getContainer();
      continue;
    }
    if (position.size() > path.size())
      return {};
    path = path.drop_front(position.size());
    aggregate = insert.getValue();
  }
  return aggregate;
}

Value initializerValue(LLVM::GlobalOp global) {
  Block *block = global ? global.getInitializerBlock() : nullptr;
  auto ret = block ? dyn_cast<LLVM::ReturnOp>(block->getTerminator())
                   : LLVM::ReturnOp{};
  return ret && ret.getNumOperands() == 1 ? ret.getOperand(0) : Value{};
}

StringRef symbolField(Value value) {
  auto address =
      value ? value.getDefiningOp<LLVM::AddressOfOp>() : LLVM::AddressOfOp{};
  return address ? address.getGlobalName() : StringRef{};
}

std::optional<uint64_t> constantField(Value value) {
  APInt constant;
  if (!value || !matchPattern(value, m_ConstantInt(&constant)) ||
      constant.getActiveBits() > 64)
    return std::nullopt;
  return constant.getZExtValue();
}

/// The integer fields of a constant row table's row, as integerStructAttr
/// builds it.
std::optional<SmallVector<uint64_t, 4>> rowFields(Attribute row,
                                                  unsigned count) {
  auto fields = dyn_cast<ArrayAttr>(row);
  if (!fields || fields.size() != count)
    return std::nullopt;
  SmallVector<uint64_t, 4> values;
  for (Attribute field : fields) {
    auto integer = dyn_cast<IntegerAttr>(field);
    if (!integer || integer.getValue().getActiveBits() > 64)
      return std::nullopt;
    values.push_back(integer.getValue().getZExtValue());
  }
  return values;
}

uint64_t storedBytes(Type type) {
  if (auto vector = dyn_cast<VectorType>(type))
    return vector.getNumElements() *
           ((vector.getElementTypeBitWidth() + 7) / 8);
  return (type.getIntOrFloatBitWidth() + 7) / 8;
}

class FootprintVerifier {
public:
  explicit FootprintVerifier(ModuleOp module)
      : module(module), symbols(module) {}

  LogicalResult run();

private:
  struct Owner {
    std::string name;
    llvm::DenseSet<uint32_t> allowed;
    SmallVector<LLVM::LLVMFuncOp> entries;
  };
  struct Store {
    Operation *operation;
    uint64_t begin;
    uint64_t end;
  };
  struct FunctionFacts {
    SmallVector<Store> stores;
    SmallVector<LLVM::LLVMFuncOp> callees;
    /// A plane write whose bytes the IR does not bound.
    Operation *open = nullptr;
    const char *openReason = nullptr;
  };

  LogicalResult readRegistrations();
  LogicalResult readActorRoots();
  void addActorEntries();
  void addPlanEntries();
  void addReferencedFunctions(LLVM::GlobalOp global,
                              SmallVectorImpl<LLVM::LLVMFuncOp> &functions);
  const FunctionFacts &facts(LLVM::LLVMFuncOp function);
  LogicalResult check(const Owner &owner);
  Owner *actor(uint32_t slot) {
    auto found = actors.find(slot);
    return found == actors.end() ? nullptr : &found->second;
  }

  ModuleOp module;
  SymbolTable symbols;
  /// Every registered root, by first byte.
  SmallVector<RootBytes> roots;
  llvm::DenseSet<uint32_t> registered;
  /// The actors whose footprint is complete, by slot; the NBA commit; the
  /// entries that write no state.
  std::map<uint32_t, Owner> actors;
  Owner nbaCommit, stateless, destroys;
  /// Whether the actor-root table carries scope records.
  bool scoped = false;
  llvm::DenseMap<Operation *, FunctionFacts> functionFacts;
  /// The actors that declare writing each root, complete or not.
  llvm::DenseMap<uint32_t, SmallVector<uint32_t>> writers;
};

// The runtime registers every static root from main: one call per root, or
// for large designs a loop over the bounds table {id, managed-root end, bit
// offset, bit width}.
LogicalResult FootprintVerifier::readRegistrations() {
  auto add = [&](uint64_t id, uint64_t offset, uint64_t width) {
    if (id == 0 || id > UINT32_MAX || offset > UINT64_MAX / 2 ||
        width > UINT32_MAX)
      return false;
    uint64_t end = offset + analysis::getNativeRootContainerBits(width);
    roots.push_back({offset / 8, (end + 7) / 8, static_cast<uint32_t>(id)});
    registered.insert(static_cast<uint32_t>(id));
    return true;
  };
  StringRef registration =
      getNativeRuntimeSymbol(NativeRuntimeEntry::NativeStateRegisterStatic);
  bool tableLoop = false;
  WalkResult walked = module.walk([&](LLVM::CallOp call) {
    if (call.getCallee() != registration)
      return WalkResult::advance();
    auto operands = call.getArgOperands();
    std::optional<uint64_t> id, offset, width;
    if (operands.size() == 4) {
      id = constantField(operands[1]);
      offset = constantField(operands[2]);
      width = constantField(operands[3]);
    }
    if (id && offset && width && add(*id, *offset, *width))
      return WalkResult::advance();
    // The loop over the bounds table loads its operands.
    if (operands.size() == 4 && operands[1].getDefiningOp<LLVM::LoadOp>()) {
      tableLoop = true;
      return WalkResult::advance();
    }
    call.emitError("registers a static root with non-constant bounds");
    return WalkResult::interrupt();
  });
  if (walked.wasInterrupted())
    return failure();
  auto bounds =
      symbols.lookup<LLVM::GlobalOp>(StringRef(staticStateBoundsName));
  if (tableLoop != static_cast<bool>(bounds))
    return module.emitError("static roots are registered from a table the "
                            "write-footprint check cannot find");
  if (bounds) {
    auto rows = dyn_cast_or_null<ArrayAttr>(bounds.getValueOrNull());
    if (!rows)
      return bounds.emitError("static root bounds table has no row array");
    for (Attribute row : rows) {
      std::optional<SmallVector<uint64_t, 4>> fields = rowFields(row, 4);
      if (!fields || !add((*fields)[0], (*fields)[2], (*fields)[3]))
        return bounds.emitError("static root bounds table has a malformed "
                                "row");
    }
  }
  llvm::sort(roots, [](const RootBytes &lhs, const RootBytes &rhs) {
    return lhs.begin < rhs.begin;
  });
  return success();
}

LogicalResult FootprintVerifier::readActorRoots() {
  auto table =
      symbols.lookup<LLVM::GlobalOp>(StringRef(aotStaticActorRootsName));
  auto rows = dyn_cast_or_null<ArrayAttr>(table.getValueOrNull());
  if (!rows)
    return table.emitError("static actor-root table has no row array");
  llvm::DenseMap<uint32_t, SmallVector<uint32_t>> written;
  std::map<uint32_t, bool> complete;
  for (Attribute row : rows) {
    // The footprint covers the words of the whole root, so the last two
    // fields, the written bits, are not read here.
    std::optional<SmallVector<uint64_t, 4>> fields = rowFields(row, 6);
    if (!fields || (*fields)[0] > UINT32_MAX || (*fields)[1] > UINT32_MAX)
      return table.emitError("static actor-root table has a malformed row");
    auto slot = static_cast<uint32_t>((*fields)[0]);
    auto state = static_cast<uint32_t>((*fields)[1]);
    uint64_t flags = (*fields)[2];
    if (state == 0) {
      // An actor whose reads alone are unknown declares complete writes.
      if (flags == TALOS_RT_STATIC_ROOT_COMPLETE ||
          flags == (TALOS_RT_STATIC_ROOT_UNSCOPED |
                    TALOS_RT_STATIC_ROOT_WRITES_COMPLETE))
        complete[slot] = true;
      else if (flags == TALOS_RT_STATIC_ROOT_UNSCOPED)
        complete[slot] = false;
      continue;
    }
    if (!registered.contains(state))
      return table.emitError("static actor-root table names unregistered "
                             "root ")
             << state;
    if (flags & TALOS_RT_STATIC_ROOT_WRITE) {
      written[slot].push_back(state);
      writers[state].push_back(slot);
    }
  }
  // Without scope records the rows serve specialization guards only, and
  // the runtime copies whole planes.
  scoped = !complete.empty();
  for (auto [slot, closed] : complete) {
    if (!closed)
      continue;
    Owner &owner = actors[slot];
    owner.name = ("actor slot " + Twine(slot)).str();
    for (uint32_t root : written.lookup(slot))
      owner.allowed.insert(root);
  }
  return success();
}

// The runtime runs an actor through its spawn plan's process descriptor
// (talos_rt_process_descriptor_v1): its native requirements, execute and
// destroy entries. A table process extends the descriptor with its table
// plan, whose functions the runtime table executor runs.
void FootprintVerifier::addActorEntries() {
  destroys.name = "the process destroy callbacks";
  for (auto global : module.getOps<LLVM::GlobalOp>()) {
    if (!global.getSymName().ends_with(".__talos_spawn_plan"))
      continue;
    Value plan = initializerValue(global);
    std::optional<uint64_t> slot = constantField(aggregateField(plan, {7}));
    if (!slot || *slot >= UINT32_MAX)
      continue;
    // An open footprint leaves the actor's entries unchecked, but not its
    // destroy callback.
    Owner *owner = actor(*slot);
    Value value = initializerValue(
        symbols.lookup<LLVM::GlobalOp>(symbolField(aggregateField(plan, {0}))));
    auto type = value ? dyn_cast<LLVM::LLVMStructType>(value.getType())
                      : LLVM::LLVMStructType{};
    if (!type || type.getBody().empty())
      continue;
    // A table process's descriptor is the first field of its record.
    auto first = dyn_cast<LLVM::LLVMStructType>(type.getBody().front());
    bool table = first && !first.getBody().empty() &&
                 isa<LLVM::LLVMStructType>(first.getBody().front());
    // The runtime calls a destroy callback (field 8) outside the actor's
    // writer bracket, on a tier switch or a cancellation: it stores nothing.
    for (int64_t field : {6, 7, 8}) {
      if (field != 8 && !owner)
        continue;
      SmallVector<int64_t, 2> path;
      if (table)
        path.push_back(0);
      path.push_back(field);
      if (auto function = symbols.lookup<LLVM::LLVMFuncOp>(
              symbolField(aggregateField(value, path)));
          function && !function.isExternal())
        (field == 8 ? destroys : *owner).entries.push_back(function);
    }
    if (table && owner)
      if (auto tablePlan = symbols.lookup<LLVM::GlobalOp>(
              symbolField(aggregateField(value, {1}))))
        addReferencedFunctions(tablePlan, owner->entries);
  }
}

// The functions `global` references, which the runtime may call.
void FootprintVerifier::addReferencedFunctions(
    LLVM::GlobalOp global, SmallVectorImpl<LLVM::LLVMFuncOp> &functions) {
  global.walk([&](LLVM::AddressOfOp address) {
    if (auto function =
            symbols.lookup<LLVM::LLVMFuncOp>(address.getGlobalName());
        function && !function.isExternal())
      functions.push_back(function);
  });
}

// Of the schedule plan's functions, the NBA commit writes the NBA roots only,
// and the runtime calls the binder and the promotion hooks without a
// footprint: they write no state. The coordinator runs eval bodies whose
// writes no actor's rows declare (CVA6's scoreboard), so its footprint is
// open.
void FootprintVerifier::addPlanEntries() {
  auto plan = symbols.lookup<LLVM::GlobalOp>(StringRef(aotSchedulePlanName));
  if (!plan)
    return;
  nbaCommit.name = "the NBA commit";
  if (auto nba = symbols.lookup<LLVM::GlobalOp>(StringRef(aotNBARootsName))) {
    Value value = initializerValue(nba);
    auto type = dyn_cast<LLVM::LLVMArrayType>(nba.getGlobalType());
    for (int64_t index = 0, count = type ? type.getNumElements() : 0;
         index != count; ++index)
      if (std::optional<uint64_t> root =
              constantField(aggregateField(value, {index, 1}))) {
        nbaCommit.allowed.insert(static_cast<uint32_t>(*root));
      }
  }
  Value fields = initializerValue(plan);
  auto addField = [&](Owner &owner, NativeSchedulePlanField field) {
    if (auto function = symbols.lookup<LLVM::LLVMFuncOp>(
            symbolField(aggregateField(fields, {static_cast<int64_t>(field)})));
        function && !function.isExternal())
      owner.entries.push_back(function);
  };
  addField(nbaCommit, NativeSchedulePlanField::NBACommit);
  stateless.name = "the schedule binder and promotion hooks";
  for (NativeSchedulePlanField field :
       {NativeSchedulePlanField::Bind,
        NativeSchedulePlanField::PromotionInvalidate,
        NativeSchedulePlanField::PromotionReady,
        NativeSchedulePlanField::PromotionInvalidateRange,
        NativeSchedulePlanField::PromotionRecheckRange})
    addField(stateless, field);
}

const FootprintVerifier::FunctionFacts &
FootprintVerifier::facts(LLVM::LLVMFuncOp function) {
  if (auto found = functionFacts.find(function); found != functionFacts.end())
    return found->second;
  FunctionFacts result;
  auto open = [&](Operation *operation, const char *reason) {
    if (!result.open) {
      result.open = operation;
      result.openReason = reason;
    }
  };
  auto bound = [&](Operation *operation, std::optional<uint64_t> offset,
                   std::optional<uint64_t> bytes, DenseI64ArrayAttr window) {
    if (offset && bytes && *offset <= UINT64_MAX - *bytes)
      result.stores.push_back({operation, *offset, *offset + *bytes});
    else if (window && window.size() == 2)
      result.stores.push_back({operation, static_cast<uint64_t>(window[0]),
                               static_cast<uint64_t>(window[1])});
    else
      open(operation, "stores to a state plane at bytes the IR does not "
                      "bound");
  };
  // A plane's base or window address, or an address derived from it, is
  // written through as the destination of a store, fill or copy, or by a
  // generated function it is handed to. A native runtime entry that writes
  // through it records its own writes. A use the walk does not follow could
  // write anywhere.
  std::function<void(Value, std::optional<uint64_t>)> follow =
      [&](Value pointer, std::optional<uint64_t> offset) {
    for (OpOperand &use : pointer.getUses()) {
      Operation *user = use.getOwner();
      if (isa<LLVM::LoadOp, LLVM::ICmpOp>(user))
        continue;
      if (auto store = dyn_cast<LLVM::StoreOp>(user)) {
        if (store.getAddr() == use.get())
          bound(user, offset, storedBytes(store.getValue().getType()), {});
        else
          open(user, "stores a state plane's address");
      } else if (auto derived = dyn_cast<LLVM::GEPOp>(user)) {
        // Only a byte offset the IR states keeps the derived address bound.
        std::optional<uint64_t> at;
        auto indices = derived.getIndices();
        if (offset && derived.getElemType().isInteger(8) &&
            indices.size() == 1)
          if (auto bytes = dyn_cast<IntegerAttr>(indices[0]);
              bytes && !bytes.getValue().isNegative() &&
              bytes.getValue().getZExtValue() <= UINT64_MAX - *offset)
            at = *offset + bytes.getValue().getZExtValue();
        follow(derived.getResult(), at);
      } else if (auto copy = dyn_cast<LLVM::MemcpyOp>(user)) {
        if (copy.getDst() == use.get())
          bound(user, offset, constantField(copy.getLen()), {});
      } else if (auto move = dyn_cast<LLVM::MemmoveOp>(user)) {
        if (move.getDst() == use.get())
          bound(user, offset, constantField(move.getLen()), {});
      } else if (auto fill = dyn_cast<LLVM::MemsetOp>(user)) {
        bound(user, offset, constantField(fill.getLen()), {});
      } else if (auto copy = dyn_cast<LLVM::MemcpyInlineOp>(user)) {
        if (copy.getDst() == use.get())
          bound(user, offset, copy.getLen().getZExtValue(), {});
      } else if (auto fill = dyn_cast<LLVM::MemsetInlineOp>(user)) {
        bound(user, offset, fill.getLen().getZExtValue(), {});
      } else if (auto call = dyn_cast<LLVM::CallOp>(user)) {
        std::optional<StringRef> callee = call.getCallee();
        if (!callee || !isNativeRuntimeSymbol(*callee))
          open(user, "hands a state plane's address to generated code");
      } else {
        open(user, "uses a state plane's address in a way the write "
                   "footprint check does not follow");
      }
    }
  };
  auto escape = [&](Operation *address, schedule::StatePlane plane,
                    std::optional<uint64_t> offset) {
    if (schedule::isCanonicalStatePlane(plane))
      follow(address->getResult(0), offset);
  };
  function.walk([&](Operation *operation) {
    if (auto store = dyn_cast<schedule::NativeStateStoreOp>(operation)) {
      if (!schedule::isCanonicalStatePlane(store.getPlane()))
        return;
      // A dynamic store changes only its written bits.
      if (DenseI64ArrayAttr bits = store.getWrittenBitsAttr();
          bits && bits.size() == 2) {
        auto begin = static_cast<uint64_t>(bits[0]);
        auto width = static_cast<uint64_t>(bits[1]);
        result.stores.push_back(
            {operation, begin / 8, (begin + width + 7) / 8});
        return;
      }
      bound(operation, store.getConstantOffset(),
            storedBytes(store.getValue().getType()), store.getWindowAttr());
      return;
    }
    if (auto address =
            dyn_cast<schedule::NativeStateWindowAddressOp>(operation))
      return escape(operation, address.getPlane(), address.getConstantOffset());
    if (auto address = dyn_cast<schedule::NativeStateAddressOp>(operation))
      return escape(operation, address.getPlane(), uint64_t{0});
    if (auto address = dyn_cast<LLVM::AddressOfOp>(operation)) {
      // A raw reference to a plane's global is its base address too.
      if (std::optional<schedule::StatePlane> plane =
              schedule::getStatePlaneOfGlobal(address.getGlobalName()))
        return escape(operation, *plane, uint64_t{0});
      // An indirect call reaches a function whose address reachable code
      // took: the address is an edge already.
      if (auto callee =
              symbols.lookup<LLVM::LLVMFuncOp>(address.getGlobalName());
          callee && !callee.isExternal())
        result.callees.push_back(callee);
      return;
    }
    auto call = dyn_cast<LLVM::CallOp>(operation);
    if (!call)
      return;
    if (std::optional<StringRef> callee = call.getCallee()) {
      if (auto target = symbols.lookup<LLVM::LLVMFuncOp>(*callee);
          target && !target.isExternal())
        result.callees.push_back(target);
      return;
    }
    if (auto allowed = ::talos::schedule::get<
            ::talos::schedule::Field::EvalAllowedCallees>(call))
      for (Attribute attribute : allowed)
        if (auto target = dyn_cast<FlatSymbolRefAttr>(attribute))
          if (auto callee = symbols.lookup<LLVM::LLVMFuncOp>(target.getAttr());
              callee && !callee.isExternal())
            result.callees.push_back(callee);
  });
  return functionFacts[function] = std::move(result);
}

// Reports the first violation of every function in the owner's closure.
LogicalResult FootprintVerifier::check(const Owner &owner) {
  SmallVector<LLVM::LLVMFuncOp> pending(owner.entries.begin(),
                                        owner.entries.end());
  llvm::DenseSet<Operation *> visited;
  for (LLVM::LLVMFuncOp entry : owner.entries)
    visited.insert(entry);
  bool verified = true;
  while (!pending.empty()) {
    LLVM::LLVMFuncOp function = pending.pop_back_val();
    const FunctionFacts &found = facts(function);
    for (LLVM::LLVMFuncOp callee : found.callees)
      if (visited.insert(callee).second)
        pending.push_back(callee);
    if (found.open) {
      found.open->emitError()
          << found.openReason << ", in " << function.getSymName() << ", run by "
          << owner.name;
      verified = false;
      continue;
    }
    for (const Store &store : found.stores) {
      auto root = llvm::partition_point(roots, [&](const RootBytes &root) {
        return root.end <= store.begin;
      });
      for (; root != roots.end() && root->begin < store.end; ++root)
        if (!owner.allowed.contains(root->id))
          break;
      if (root == roots.end() || root->begin >= store.end)
        continue;
      InFlightDiagnostic diagnostic =
          store.operation->emitError()
          << "stores state plane bytes [" << store.begin << ", " << store.end
          << ") of static root " << root->id
          << " outside the write footprint of " << owner.name << ", in "
          << function.getSymName();
      for (uint32_t slot : writers.lookup(root->id))
        diagnostic.attachNote()
            << "actor slot " << slot << " declares writing the root"
            << (actor(slot) ? "" : ", with an open footprint");
      verified = false;
      break;
    }
  }
  return success(verified);
}

LogicalResult FootprintVerifier::run() {
  // Only a schedule with footprints lets the runtime copy less than the
  // whole plane.
  if (!symbols.lookup(StringRef(aotStaticActorRootsName)))
    return success();
  if (failed(readRegistrations()) || failed(readActorRoots()))
    return failure();
  if (!scoped)
    return success();
  addActorEntries();
  addPlanEntries();
  bool verified = true;
  for (auto &[slot, owner] : actors)
    verified &= succeeded(check(owner));
  verified &= succeeded(check(nbaCommit));
  verified &= succeeded(check(stateless));
  verified &= succeeded(check(destroys));
  return success(verified);
}

} // namespace

LogicalResult verifyNativeWriteFootprints(ModuleOp module) {
  return FootprintVerifier(module).run();
}

namespace {
class VerifyNativeWriteFootprintsPass final
    : public impl::VerifyNativeWriteFootprintsPassBase<
          VerifyNativeWriteFootprintsPass> {
public:
  void runOnOperation() override {
    if (failed(verifyNativeWriteFootprints(getOperation())))
      return signalPassFailure();
    markAllAnalysesPreserved();
  }
};
} // namespace
} // namespace detail
} // namespace talos
