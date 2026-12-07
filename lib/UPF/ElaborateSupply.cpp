#include "ElaborateSupply.h"
#include "SupplyStorage.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "llvm/ADT/DenseMap.h"
#include <map>

using namespace mlir;
namespace talos {
namespace {

Value integer(OpBuilder &b, Location loc, int64_t value, unsigned width) {
  return arith::ConstantIntOp::create(b, loc, value, width);
}
Value storageRef(OpBuilder &b, Location loc, Value context, Type type,
                 uint64_t id) {
  auto reference = sim::RefType::get(b.getContext(), type);
  return sim::SimContextStorageOp::create(b, loc, reference, context, id);
}

struct SupplyWrite {
  upf_detail::Descriptor cell;
  Value supply, timeRef, stateRef, time, encodedState, value, conflict;

  void publish(OpBuilder &b, Location loc) const {
    upf_detail::storeSupplyStorage(b, loc, supply, cell, value);
    sim::SimRefStoreOp::create(b, loc, time, timeRef);
    sim::SimRefStoreOp::create(b, loc, encodedState, stateRef);
  }
};

// Both HDL controls target the same physical root history, including aliases.
// Construct the conflict check separately so a named power state can validate
// every affected root before publishing any of its assignments.
struct SupplyWrites {
  struct History {
    uint64_t time, state;
  };
  llvm::DenseMap<uint64_t, History> histories;
  llvm::function_ref<uint64_t(Location, StringRef, Type)> createStorage;

  explicit SupplyWrites(
      llvm::function_ref<uint64_t(Location, StringRef, Type)> createStorage)
      : createStorage(createStorage) {}

  SupplyWrite prepare(OpBuilder &b, Location loc, Value context,
                      upf_detail::Descriptor cell, Value state, Value now) {
    auto id = cell.id;
    auto found = histories.find(id);
    if (found == histories.end()) {
      std::string label = "__upf_supply_state_write." + std::to_string(id);
      auto timeID = createStorage(loc, label + ".time", b.getI64Type());
      auto stateID = createStorage(loc, label + ".state", b.getI32Type());
      found = histories.try_emplace(id, History{timeID, stateID}).first;
    }
    Value supply = upf_detail::handle(b, loc, context, cell);
    Value timeRef =
        storageRef(b, loc, context, b.getI64Type(), found->second.time);
    Value stateRef =
        storageRef(b, loc, context, b.getI32Type(), found->second.state);
    Value previousTime =
        sim::SimRefLoadOp::create(b, loc, b.getI64Type(), timeRef);
    Value previous =
        sim::SimRefLoadOp::create(b, loc, b.getI32Type(), stateRef);
    Value one = integer(b, loc, 1, 32);
    // Keep zero as the marker for no preceding direct write.
    Value encoded = arith::AddIOp::create(b, loc, state, one);
    Value conflict =
        conflictingStateWrite(b, loc, previousTime, previous, now, encoded);
    // IEEE 1801-2018 9.3.1 (upf.txt:14226-14230) preserves voltage.
    constexpr int64_t stateMask = 3;
    Value voltageMask = integer(b, loc, ~stateMask, 64);
    Value old = upf_detail::loadSupplyStorage(b, loc, supply, cell);
    Value kept = arith::AndIOp::create(b, loc, old, voltageMask);
    Value bits = arith::ExtUIOp::create(b, loc, b.getI64Type(), state);
    Value value = arith::OrIOp::create(b, loc, kept, bits);
    return {cell, supply, timeRef, stateRef, now, encoded, value, conflict};
  }

  // IEEE 1801-2018 uses one simulation cycle for set_supply_state and
  // set_power_state (upf.txt:21259,21409,22803,22822,22842). IEEE 1800-2023
  // calls the timestamp-zero slot a simulation cycle (lrm-2023.txt:74426),
  // so compare writes across all regions at the same timestamp. Ordinary
  // supply_on and supply_off follow their own rules and are untracked here.
  static Value conflictingStateWrite(OpBuilder &b, Location loc,
                                     Value previousTime, Value previous,
                                     Value now, Value requested) {
    Value zero = integer(b, loc, 0, 32);
    Value written =
        arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne, previous, zero);
    Value sameTime = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                           previousTime, now);
    Value different = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne,
                                            previous, requested);
    Value sameSlot = arith::AndIOp::create(b, loc, written, sameTime);
    return arith::AndIOp::create(b, loc, sameSlot, different);
  }
};

Value named(OpBuilder &b, Location loc, Value actual, StringAttr name) {
  Value literal = sim::SimStringLiteralOp::create(b, loc, name);
  Value compare = sim::SimStringCompareOp::create(b, loc, b.getI32Type(),
                                                  actual, literal, false);
  Value zero = integer(b, loc, 0, 32);
  return arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq, compare, zero);
}

void reportPowerStateError(OpBuilder &b, Location loc, Value context,
                           Value object, Value state, StringRef error,
                           Block *complete) {
  sim::SimErrorOp::create(b, loc, context);
  Value text = sim::SimBytesConstantOp::create(
      b, loc,
      (Twine("UPF set_power_state failed for %s.%s: ") + error +
       " (IEEE 1801-2018 11.2.3.3.9)")
          .str());
  constexpr uint32_t stderrDescriptor = 0x80000002u;
  Value output = integer(b, loc, stderrDescriptor, 32);
  sim::SimDisplayOp::create(
      b, loc, context, output, ValueRange{text, object, state}, true,
      sim::Radix::Decimal, b.getDenseI32ArrayAttr({0, 8, 8}), StringAttr{},
      StringAttr{}, IntegerAttr{}, IntegerAttr{});
  Value result = integer(b, loc, 0, 1);
  cf::BranchOp::create(b, loc, complete, ValueRange{result});
}

struct PreparedSelection {
  Value marker, time, selected, conflict;
};

PreparedSelection prepareSelection(
    OpBuilder &b, Location loc, Value context, Value now,
    const upf_detail::PowerStateSelectionWrite &request) {
  Value marker = upf_detail::handle(b, loc, context, request.selection);
  Value time = upf_detail::handle(b, loc, context, request.time);
  Value previous = sim::SimRefLoadOp::create(b, loc, b.getI32Type(), marker);
  Value previousTime = sim::SimRefLoadOp::create(b, loc, b.getI64Type(), time);
  Value selected = integer(b, loc, request.id, 32);
  Value conflict = SupplyWrites::conflictingStateWrite(
      b, loc, previousTime, previous, now, selected);

  auto matches = [&](ArrayRef<unsigned> states) -> Value {
    Value any = integer(b, loc, 0, 1);
    for (unsigned state : states) {
      Value id = integer(b, loc, state, 32);
      Value equal = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                          previous, id);
      any = arith::OrIOp::create(b, loc, any, equal);
    }
    return any;
  };
  // IEEE 1801-2018 9.3.1/11.2.3.3.9 (upf.txt:14292-14294,21408-21409)
  // allows related same-cycle selections. Preserve the finer state if
  // the later request only restates its abstraction.
  if (!request.related.empty()) {
    Value related = matches(request.related);
    Value one = integer(b, loc, 1, 1);
    Value unrelated = arith::XOrIOp::create(b, loc, related, one);
    conflict = arith::AndIOp::create(b, loc, conflict, unrelated);
  }
  if (!request.refinements.empty()) {
    Value alreadyRefined = matches(request.refinements);
    Value sameTime = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                             previousTime, now);
    Value keep = arith::AndIOp::create(b, loc, sameTime, alreadyRefined);
    selected = arith::SelectOp::create(b, loc, keep, previous, selected);
  }
  return {marker, time, selected, conflict};
}

void applyPowerState(OpBuilder &b, Location loc, Value context, Value object,
                     Value state, Block *complete,
                     const upf_detail::PowerStateCommandPlan &plan,
                     SupplyWrites &writes) {
  if (!plan.error.empty()) {
    reportPowerStateError(b, loc, context, object, state, plan.error, complete);
    return;
  }
  Value now = sim::SimTimeNowOp::create(b, loc, b.getI64Type(), context);
  Value conflict = integer(b, loc, 0, 1);
  SmallVector<PreparedSelection> markers;
  for (const auto &request : plan.markers) {
    auto marker = prepareSelection(b, loc, context, now, request);
    conflict = arith::OrIOp::create(b, loc, conflict, marker.conflict);
    markers.push_back(marker);
  }
  SmallVector<SupplyWrite> prepared;
  for (auto target : plan.supplies) {
    Value value = integer(b, loc, target.state, 32);
    auto write = writes.prepare(b, loc, context, target.storage, value, now);
    conflict = arith::OrIOp::create(b, loc, conflict, write.conflict);
    prepared.push_back(write);
  }
  auto *apply = new Block, *error = new Block;
  Region &region = *b.getInsertionBlock()->getParent();
  region.push_back(apply);
  region.push_back(error);
  cf::CondBranchOp::create(b, loc, conflict, error, apply);
  b.setInsertionPointToEnd(error);
  reportPowerStateError(
      b, loc, context, object, state,
      "conflicting state or supply writes in one simulation time slot",
      complete);
  // IEEE 1801-2018 9.3.1 (upf.txt:14269-14270): validate the whole
  // recursive operation before publishing any of its supply or state writes.
  b.setInsertionPointToEnd(apply);
  for (const auto &write : prepared)
    write.publish(b, loc);
  for (auto marker : markers) {
    sim::SimRefStoreOp::create(b, loc, now, marker.time);
    sim::SimRefStoreOp::create(b, loc, marker.selected, marker.marker);
  }
  Value result = integer(b, loc, 1, 1);
  cf::BranchOp::create(b, loc, complete, ValueRange{result});
}

void lowerSetPowerState(upf::UPFSetPowerStateOp op,
                        const upf_detail::PowerStateControls &controls,
                        SupplyWrites &writes) {
  Location loc = op.getLoc();
  OpBuilder b(op.getContext());
  Value context = op.getExecutionContext(), object = op.getObject();
  Value state = op.getState();
  Region &region = *op->getParentRegion();
  Block *entry = op->getBlock();
  Block *complete = entry->splitBlock(Block::iterator(op.getOperation()));
  Value result = complete->addArgument(b.getI1Type(), loc);
  op.getSuccess().replaceAllUsesWith(result);
  op.erase();

  auto block = [&] {
    auto *next = new Block;
    region.push_back(next);
    return next;
  };
  Block *error = block();
  SmallVector<const upf_detail::PowerStateControl *> ordered;
  for (auto &item : controls)
    ordered.push_back(&item.second);
  llvm::sort(ordered, [](auto lhs, auto rhs) {
    return lhs->name.getValue() < rhs->name.getValue();
  });
  b.setInsertionPointToEnd(entry);
  for (auto control : ordered) {
    Block *selectState = block(), *nextObject = block();
    Value match = named(b, loc, object, control->name);
    cf::CondBranchOp::create(b, loc, match, selectState, nextObject);
    b.setInsertionPointToEnd(selectState);
    if (!control->unsupported.empty()) {
      reportPowerStateError(b, loc, context, object, state,
                            control->unsupported, complete);
      b.setInsertionPointToEnd(nextObject);
      continue;
    }
    for (const auto &plan : control->states) {
      Block *apply = block(), *nextState = block();
      Value match = named(b, loc, state, plan.name);
      cf::CondBranchOp::create(b, loc, match, apply, nextState);
      b.setInsertionPointToEnd(apply);
      applyPowerState(b, loc, context, object, state, complete, plan, writes);
      b.setInsertionPointToEnd(nextState);
    }
    cf::BranchOp::create(b, loc, error);
    b.setInsertionPointToEnd(nextObject);
  }
  cf::BranchOp::create(b, loc, error);
  b.setInsertionPointToEnd(error);
  reportPowerStateError(b, loc, context, object, state,
                        "unknown supply set or power state", complete);
}
} // namespace

LogicalResult lowerSupplyAccesses(
    sim::SimDesignOp design, ArrayRef<SupplyTableEntry> entries,
    const upf_detail::PowerStateControls &stateControls,
    llvm::function_ref<uint64_t(Location, StringRef, Type)> createStorage) {
  SupplyWrites writes(createStorage);
  SmallVector<Operation *> accesses;
  design.walk([&](Operation *op) {
    if (isa<sim::SimSupplyControlOp, sim::SimSupplyStateSetOp,
            sim::SimSupplyReadOp, upf::UPFSetPowerStateOp>(op))
      accesses.push_back(op);
  });
  for (auto *op : accesses) {
    if (auto setPowerState = dyn_cast<upf::UPFSetPowerStateOp>(op)) {
      lowerSetPowerState(setPowerState, stateControls, writes);
      continue;
    }
    auto control = dyn_cast<sim::SimSupplyControlOp>(op);
    auto setState = dyn_cast<sim::SimSupplyStateSetOp>(op);
    bool writing = control || setState;
    Location loc = op->getLoc();
    OpBuilder b(op->getContext());
    Value context = op->getOperand(0), name = op->getOperand(1);
    Value state;
    if (control)
      state = control.getState();
    if (setState)
      state = setState.getState();
    Value voltage = control ? control.getVoltage() : Value{};
    bool changingStateOnly = bool(setState);
    Region &body = *op->getParentRegion();
    Block *entry = op->getBlock();
    Block *done = entry->splitBlock(Block::iterator(op));
    Value result =
        done->addArgument(writing ? b.getI1Type() : b.getI64Type(), loc);
    op->getResult(0).replaceAllUsesWith(result);
    op->erase();
    auto block = [&] {
      auto *result = new Block;
      body.push_back(result);
      return result;
    };
    auto integer = [&](int64_t value, unsigned width) -> Value {
      return arith::ConstantIntOp::create(b, loc, value, width);
    };
    auto real = [&](double value) -> Value {
      return arith::ConstantOp::create(b, loc, b.getF64FloatAttr(value));
    };
    Block *lookup = block(), *error = block();
    Block *conflict = changingStateOnly ? block() : nullptr;
    b.setInsertionPointToEnd(entry);
    Value scaled, on;
    if (voltage) {
      // IEEE 1801-2018 11.2.2/11.2.3.5.4 use signed32 microvolts and SV
      // nearest-integer conversion. Guard the rounded range before conversion,
      // including NaN/Inf, so native and wasm32 cannot overflow or trap.
      scaled = arith::MulFOp::create(b, loc, voltage, real(1000000.0));
      Value lower = arith::CmpFOp::create(b, loc, arith::CmpFPredicate::OGT,
                                          scaled, real(-2147483648.5));
      Value upper = arith::CmpFOp::create(b, loc, arith::CmpFPredicate::OLT,
                                          scaled, real(2147483647.5));
      Value valid = arith::AndIOp::create(b, loc, lower, upper);
      Value off = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                       state, integer(0, 32));
      on = arith::XOrIOp::create(b, loc, off, integer(1, 1));
      valid = arith::OrIOp::create(b, loc, off, valid);
      Value validState = arith::CmpIOp::create(
          b, loc, arith::CmpIPredicate::ule, state, integer(2, 32));
      valid = arith::AndIOp::create(b, loc, validState, valid);
      cf::CondBranchOp::create(b, loc, valid, lookup, error);
    } else if (changingStateOnly) {
      constexpr int64_t undetermined = 3;
      Value maximum = integer(undetermined, 32);
      Value valid = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ule,
                                          state, maximum);
      cf::CondBranchOp::create(b, loc, valid, lookup, error);
    } else {
      cf::BranchOp::create(b, loc, lookup);
    }
    struct Match {
      upf_detail::Descriptor cell;
      Block *body;
    };
    std::map<uint64_t, Match> matches;
    b.setInsertionPointToEnd(lookup);
    for (const auto &item : entries) {
      Block *next = block();
      Block *matched = error;
      // Queries sample every root, including a protected computed output
      // (11.2.3.2.6). Write permissions must not hide such read-only aliases.
      if (!writing || item.writable) {
        auto [found, inserted] =
            matches.try_emplace(item.storage.id, Match{item.storage, nullptr});
        if (inserted)
          found->second.body = block();
        matched = found->second.body;
      }
      Value literal = sim::SimStringLiteralOp::create(b, loc, item.name);
      Value compare = sim::SimStringCompareOp::create(b, loc, b.getI32Type(),
                                                      name, literal, false);
      Value equal = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                          compare, integer(0, 32));
      cf::CondBranchOp::create(b, loc, equal, matched, next);
      b.setInsertionPointToEnd(next);
    }
    cf::BranchOp::create(b, loc, error);
    for (auto &[id, match] : matches) {
      auto cell = match.cell;
      b.setInsertionPointToEnd(match.body);
      if (!writing) {
        Value ref = upf_detail::handle(b, loc, context, cell);
        // 11.2.3.2.1/.6 sample UPF_CURRENT_VALUE. Like an ordinary HDL read,
        // this does not synchronously run a pending switch propagation process
        // (9.2.3) or establish a deferred object mirror (11.2.3.4).
        Value value = upf_detail::loadSupplyStorage(b, loc, ref, cell);
        cf::BranchOp::create(b, loc, done, ValueRange{value});
        continue;
      }
      if (changingStateOnly) {
        Value now = sim::SimTimeNowOp::create(b, loc, b.getI64Type(), context);
        auto update = writes.prepare(b, loc, context, cell, state, now);
        auto *store = block();
        cf::CondBranchOp::create(b, loc, update.conflict, conflict, store);
        b.setInsertionPointToEnd(store);
        update.publish(b, loc);
        cf::BranchOp::create(b, loc, done, ValueRange{integer(1, 1)});
        continue;
      }
      Value ref = upf_detail::handle(b, loc, context, cell);
      Value safe = arith::SelectOp::create(b, loc, on, scaled, real(0.0));
      Value microvolts =
          sim::SimRealToIntegerOp::create(b, loc, b.getI32Type(), safe, true);
      Value bits = arith::ExtUIOp::create(b, loc, b.getI64Type(), microvolts);
      bits = arith::ShLIOp::create(b, loc, bits, integer(2, 64));
      // Preserve physical PARTIAL_ON even under a global 6.47 translation;
      // only policy evaluation and get_supply_on_state apply translation.
      Value stateBits = arith::ExtUIOp::create(b, loc, b.getI64Type(), state);
      bits = arith::OrIOp::create(b, loc, bits, stateBits);
      // 11.2.3.3.5 explicitly writes OFF,0, unlike the general summary in
      // 9.3.1. Follow the function-specific text and algorithm. Publish the
      // complete pair once; propagation follows ordinary logic scheduling
      // (9.2.2/9.2.3), rather than synchronously running other HDL processes.
      Value value = arith::SelectOp::create(b, loc, on, bits, integer(0, 64));
      upf_detail::storeSupplyStorage(b, loc, ref, cell, value);
      cf::BranchOp::create(b, loc, done, ValueRange{integer(1, 1)});
    }
    auto report = [&](Block *target, StringRef reason) {
      b.setInsertionPointToEnd(target);
      sim::SimErrorOp::create(b, loc, context);
      Value message = sim::SimBytesConstantOp::create(b, loc, reason);
      constexpr uint32_t stderrDescriptor = 0x80000002u;
      Value output = integer(stderrDescriptor, 32);
      sim::SimDisplayOp::create(
          b, loc, context, output, ValueRange{message, name}, true,
          sim::Radix::Decimal, b.getDenseI32ArrayAttr({0, 8}), StringAttr{},
          StringAttr{}, IntegerAttr{}, IntegerAttr{});
      // Keep the unsuccessful simulation status. The standard does not
      // specify a value after a failed query, so use UNDETERMINED,0.
      Value fallback = integer(writing ? 0 : 3, writing ? 1 : 64);
      cf::BranchOp::create(b, loc, done, ValueRange{fallback});
    };
    if (changingStateOnly) {
      report(error,
             "UPF set_supply_state failed for %s: unknown/protected root "
             "or invalid state (IEEE 1801-2018 11.2.3.3.7)");
      report(conflict, "UPF set_supply_state failed for %s: different supply "
                       "states in one simulation time slot "
                       "(IEEE 1801-2018 11.2.3.3.7)");
    } else if (writing) {
      report(error,
             "UPF supply control failed for %s: unknown/protected root or "
             "invalid voltage/state (IEEE 1801-2018 11.2.3.3.4-.6)");
    } else {
      report(error, "UPF supply query failed for %s: unknown supply "
                    "(IEEE 1801-2018 11.2.3.2.6)");
    }
  }
  return success();
}
} // namespace talos
