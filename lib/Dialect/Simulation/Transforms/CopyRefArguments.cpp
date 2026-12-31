//===- CopyRefArguments.cpp - Copy private automatics through ref formals -===//
//
// A local passed to a function's ref formal (IEEE 1800-2023 13.5.2) escapes
// into an argument reference, so it lives in a runtime box. A function
// returns without suspending its caller (13.4 a, b), and a process it spawns
// cannot refer to the formal (9.3.2). If it kills its own process (13.4 c),
// the caller's automatic ends with that process. Only static variables can be
// referenced hierarchically (6.21, 13.3.1, 13.4.2), and in simulation IR a
// `ref.alloc` cell is reachable only through its SSA uses. When every use of a
// cell is a whole load, a store into it, or a reference of its own type
// passed once to a call whose callee only loads and stores that formal whole,
// nothing but the callee reads or writes the cell while the call runs.
// Passing the value in and returning the final value then shows the caller
// and the callee the same changes, and the cell no longer escapes, so mem2reg
// promotes it.
//
// The callee is cloned once per set of copied formals: class method tables
// and the other callers keep the reference form. VPI frames show the caller's
// automatics and the called function as it is in the source (37.43, 37.44),
// so the pass runs only without VPI. In the clone each copied
// formal takes the value and initializes a local cell, and every return also
// returns the final value of each cell the function stores into.
//
//===----------------------------------------------------------------------===//

#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"

#include <limits>
#include <map>
#include <utility>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMCOPYREFARGUMENTSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

/// Whether `callee` only loads and stores its reference formal at `position`
/// whole.
bool copiesFormal(sim::SimFuncOp callee, unsigned position) {
  if (!callee || callee.isExternal() ||
      callee.getEntryKind() != sim::EntryKind::Function ||
      position >= callee.getNumArguments())
    return false;
  BlockArgument formal = callee.getArgument(position);
  if (!isa<sim::ArgumentRefType>(formal.getType()))
    return false;
  return llvm::all_of(formal.getUses(), [&](OpOperand &use) {
    if (isa<sim::SimArgumentRefLoadOp>(use.getOwner()))
      return true;
    if (auto store = dyn_cast<sim::SimArgumentRefStoreOp>(use.getOwner()))
      return !store.getMask() && store.getReference() == formal;
    auto notify = dyn_cast<sim::SimContainerNotifyOwnerOp>(use.getOwner());
    return notify && notify.getReference() == formal;
  });
}

/// One call operand that passes a cell by reference.
struct Copy {
  unsigned position;
  Value cell;
};

class TalosSimCopyRefArgumentsPass final
    : public impl::TalosSimCopyRefArgumentsPassBase<
          TalosSimCopyRefArgumentsPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    SymbolTable symbols(design);
    nextCodeUnit = 1;
    scopes.clear();
    clones.clear();
    for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>()) {
      if (unit.getId() == std::numeric_limits<uint64_t>::max())
        return;
      nextCodeUnit = std::max(nextCodeUnit, unit.getId() + 1);
      scopes[unit.getId()] = unit.getScopeId();
    }
    SmallVector<sim::SimFuncOp> pending(design.getOps<sim::SimFuncOp>());
    while (!pending.empty()) {
      sim::SimFuncOp function = pending.pop_back_val();
      // In walk order, so clones are named and numbered deterministically.
      llvm::MapVector<Operation *, SmallVector<Copy>> calls;
      function.walk([&](sim::SimRefAllocOp allocation) {
        collect(allocation.getResult(), symbols, calls);
      });
      for (auto &[operation, copies] : calls)
        rewrite(cast<sim::SimCallOp>(operation), copies, symbols, design,
                pending);
    }
  }

private:
  /// Record the calls that `cell` is passed to if every use of it is a whole
  /// load, a store into it, or a reference passed once to a call whose
  /// callee copies that formal.
  void collect(Value cell, SymbolTable &symbols,
               llvm::MapVector<Operation *, SmallVector<Copy>> &calls) {
    SmallVector<std::pair<sim::SimCallOp, unsigned>> sites;
    for (OpOperand &use : cell.getUses()) {
      Operation *user = use.getOwner();
      if (isa<sim::SimRefLoadOp>(user))
        continue;
      if (auto store = dyn_cast<sim::SimRefStoreOp>(user)) {
        if (store.getReference() != cell)
          return;
        continue;
      }
      if (auto notify = dyn_cast<sim::SimContainerNotifyOwnerOp>(user)) {
        if (notify.getReference() != cell)
          return;
        continue;
      }
      // A formal may view an equivalent packed type (6.22.2 c); only a
      // reference of the cell's own type passes the cell's value unchanged.
      auto reference = dyn_cast<sim::SimArgumentRefFromRefOp>(user);
      if (!reference || reference.getResult().getType().getElementType() !=
                            cast<sim::RefType>(cell.getType()).getElementType())
        return;
      for (OpOperand &passed : reference.getResult().getUses()) {
        auto call = dyn_cast<sim::SimCallOp>(passed.getOwner());
        if (!call || !copiesFormal(symbols.lookup<sim::SimFuncOp>(
                                       call.getCalleeAttr().getAttr()),
                                   passed.getOperandNumber()))
          return;
        sites.emplace_back(call, passed.getOperandNumber());
      }
    }
    // A second reference to the cell in the same call would alias the first.
    for (auto [index, site] : llvm::enumerate(sites))
      for (auto &other : llvm::drop_begin(sites, index + 1))
        if (other.first == site.first)
          return;
    for (auto [call, position] : sites)
      calls[call].push_back({position, cell});
  }

  /// Call the clone of the callee that takes the cells' values, and store the
  /// values it returns back into the cells it writes.
  void rewrite(sim::SimCallOp call, SmallVector<Copy> &copies,
               SymbolTable &symbols, sim::SimDesignOp design,
               SmallVectorImpl<sim::SimFuncOp> &pending) {
    llvm::sort(copies, [](const Copy &lhs, const Copy &rhs) {
      return lhs.position < rhs.position;
    });
    auto callee =
        symbols.lookup<sim::SimFuncOp>(call.getCalleeAttr().getAttr());
    SmallVector<unsigned> positions;
    for (const Copy &copy : copies)
      positions.push_back(copy.position);
    auto [clone, written] =
        getClone(callee, positions, symbols, design, pending);

    OpBuilder builder(call);
    Location location = call.getLoc();
    SmallVector<Value> operands(call.getOperands());
    SmallVector<Operation *> references;
    for (const Copy &copy : copies) {
      references.push_back(operands[copy.position].getDefiningOp());
      operands[copy.position] = sim::SimRefLoadOp::create(
          builder, location,
          cast<sim::RefType>(copy.cell.getType()).getElementType(), copy.cell);
    }
    SmallVector<Type> results(call.getResultTypes());
    SmallVector<Value> outputs;
    for (auto [copy, writes] : llvm::zip_equal(copies, written))
      if (writes) {
        results.push_back(
            cast<sim::RefType>(copy.cell.getType()).getElementType());
        outputs.push_back(copy.cell);
      }
    ArrayAttr resultAttributes = call.getResAttrsAttr();
    if (resultAttributes) {
      SmallVector<Attribute> extended(resultAttributes.getValue());
      extended.append(outputs.size(), builder.getDictionaryAttr({}));
      resultAttributes = builder.getArrayAttr(extended);
    }
    auto replacement = sim::SimCallOp::create(
        builder, location, results, FlatSymbolRefAttr::get(clone), operands,
        call.getArgAttrsAttr(), resultAttributes);
    replacement->setDiscardableAttrs(call->getDiscardableAttrDictionary());
    // The frozen source call site names the original function; without VPI
    // nothing reads it.
    sim::remove<sim::metadata::VpiCallSite>(replacement);
    for (auto [old, result] :
         llvm::zip(call.getResults(), replacement.getResults()))
      old.replaceAllUsesWith(result);
    for (auto [cell, value] : llvm::zip_equal(
             outputs,
             replacement.getResults().drop_front(call.getNumResults())))
      sim::SimRefStoreOp::create(builder, location, value, cell);
    call.erase();
    for (Operation *reference : references)
      if (reference->use_empty())
        reference->erase();
    argumentsCopied += copies.size();
  }

  /// The clone of `callee` that takes the formals at `positions` by value,
  /// and for each of them whether the clone returns its final value.
  std::pair<StringAttr, SmallVector<bool>>
  getClone(sim::SimFuncOp callee, ArrayRef<unsigned> positions,
           SymbolTable &symbols, sim::SimDesignOp design,
           SmallVectorImpl<sim::SimFuncOp> &pending) {
    auto key =
        std::make_pair(callee.getOperation(), SmallVector<unsigned>(positions));
    auto found = clones.find(key);
    if (found != clones.end())
      return found->second;

    OpBuilder builder(callee.getContext());
    builder.setInsertionPointAfter(callee);
    auto clone = cast<sim::SimFuncOp>(builder.clone(*callee));
    SmallString<64> base;
    (callee.getSymName() + ".__talos_copy_in_out").toVector(base);
    unsigned counter = 0;
    clone.setSymName(SymbolTable::generateSymbolName<64>(
        base,
        [&](StringRef candidate) {
          return symbols.lookup(candidate) != nullptr;
        },
        counter));
    symbols.insert(clone);
    SymbolTable::setSymbolVisibility(clone, SymbolTable::Visibility::Private);
    // The clone implements no class method and no DPI export, and its frame
    // no longer matches the source bindings VPI would describe (37.43).
    sim::remove<sim::metadata::ClassMethod>(clone);
    sim::remove<sim::metadata::Bindings>(clone);
    sim::remove<sim::metadata::VoidFunction>(clone);
    for (NamedAttribute attribute :
         llvm::to_vector(clone->getDiscardableAttrs()))
      if (isa_and_nonnull<dpi::DPIDialect>(attribute.getNameDialect()))
        clone->removeDiscardableAttr(attribute.getName());
    uint64_t codeUnit = nextCodeUnit++;
    clone.setCodeUnitIdAttr(builder.getI64IntegerAttr(codeUnit));

    FunctionType type = clone.getFunctionType();
    SmallVector<Type> inputs(type.getInputs());
    SmallVector<Type> results(type.getResults());
    SmallVector<Value> outputs;
    SmallVector<bool> written;
    // Create every cell before rewriting the accesses, which may include the
    // block's first operation, where the builder inserts.
    builder.setInsertionPointToStart(&clone.getBody().front());
    SmallVector<Value> cells;
    SmallVector<SmallVector<Operation *>> accesses;
    for (unsigned position : positions) {
      BlockArgument formal = clone.getArgument(position);
      Type element =
          cast<sim::ArgumentRefType>(formal.getType()).getElementType();
      accesses.emplace_back(formal.getUsers());
      formal.setType(element);
      inputs[position] = element;
      cells.push_back(sim::SimRefAllocOp::create(
          builder, formal.getLoc(),
          sim::RefType::get(builder.getContext(), element), formal));
    }
    for (auto [cell, users] : llvm::zip_equal(cells, accesses)) {
      Type element = cast<sim::RefType>(cell.getType()).getElementType();
      bool writes = false;
      for (Operation *user : users) {
        OpBuilder local(user);
        if (auto load = dyn_cast<sim::SimArgumentRefLoadOp>(user)) {
          load.getResult().replaceAllUsesWith(
              sim::SimRefLoadOp::create(local, load.getLoc(), element, cell));
        } else if (auto store = dyn_cast<sim::SimArgumentRefStoreOp>(user)) {
          sim::SimRefStoreOp::create(local, store.getLoc(), store.getValue(),
                                     cell);
          writes = true;
        } else {
          // The clone's private automatic cell is never watched by any
          // process, so container owner notifications on it are no-ops.
          (void)cast<sim::SimContainerNotifyOwnerOp>(user);
        }
        user->erase();
      }
      written.push_back(writes);
      if (writes) {
        results.push_back(element);
        outputs.push_back(cell);
      }
    }
    clone.walk([&](sim::SimReturnOp ret) {
      OpBuilder local(ret);
      for (Value cell : outputs)
        ret.getOperandsMutable().append(
            sim::SimRefLoadOp::create(
                local, ret.getLoc(),
                cast<sim::RefType>(cell.getType()).getElementType(), cell)
                .getResult());
    });
    clone.setFunctionType(
        FunctionType::get(builder.getContext(), inputs, results));
    if (ArrayAttr resultAttributes = clone.getResAttrsAttr()) {
      SmallVector<Attribute> extended(resultAttributes.getValue());
      extended.append(outputs.size(), builder.getDictionaryAttr({}));
      clone.setResAttrsAttr(builder.getArrayAttr(extended));
    }

    builder.setInsertionPointToEnd(&design.getBody().front());
    sim::SimCodeUnitDeclOp::create(
        builder, callee.getLoc(), codeUnit,
        scopes.lookup(callee.getCodeUnitId().value_or(0)),
        sim::EntryKind::Function, clone.getSymName(),
        builder.getStringAttr("function taking ref arguments by value"),
        builder.getUnitAttr());
    pending.push_back(clone);
    functionsCopied += 1;
    return clones[key] = {clone.getSymNameAttr(), written};
  }

  uint64_t nextCodeUnit = 1;
  DenseMap<uint64_t, uint64_t> scopes;
  std::map<std::pair<Operation *, SmallVector<unsigned>>,
           std::pair<StringAttr, SmallVector<bool>>>
      clones;
};

} // namespace
} // namespace talos
