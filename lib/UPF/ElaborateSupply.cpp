#include "ElaborateSupply.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "llvm/ADT/DenseMap.h"
#include <map>

using namespace mlir;
namespace talos {
static void writeSupplyState(OpBuilder &b, Location loc, Value context,
                             Value ref, Value state, Value timeRef,
                             Value stateRef, Block *conflict, Block *complete) {
  auto integer = [&](int64_t value, unsigned width) -> Value {
    return arith::ConstantIntOp::create(b, loc, value, width);
  };
  Value now = sim::SimTimeNowOp::create(b, loc, b.getI64Type(), context);
  Value previousTime =
      sim::SimRefLoadOp::create(b, loc, b.getI64Type(), timeRef);
  Value previous = sim::SimRefLoadOp::create(b, loc, b.getI32Type(), stateRef);
  Value one = integer(1, 32);
  // Keep the zero-initialized value as the marker for no preceding write.
  Value encoded = arith::AddIOp::create(b, loc, state, one);
  Value zero = integer(0, 32);
  Value written =
      arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne, previous, zero);
  Value sameTime = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq,
                                         previousTime, now);
  Value different = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne,
                                          previous, encoded);
  Value sameSlot = arith::AndIOp::create(b, loc, written, sameTime);
  Value collision = arith::AndIOp::create(b, loc, sameSlot, different);
  auto *store = new Block;
  b.getInsertionBlock()->getParent()->push_back(store);
  cf::CondBranchOp::create(b, loc, collision, conflict, store);
  b.setInsertionPointToEnd(store);
  // IEEE 1801-2018 9.3.1 (upf.txt:14226-14230) preserves voltage.
  constexpr int64_t stateMask = 3;
  Value voltageMask = integer(~stateMask, 64);
  Value old = sim::SimRefLoadOp::create(b, loc, b.getI64Type(), ref);
  Value kept = arith::AndIOp::create(b, loc, old, voltageMask);
  Value bits = arith::ExtUIOp::create(b, loc, b.getI64Type(), state);
  Value value = arith::OrIOp::create(b, loc, kept, bits);
  sim::SimRefStoreOp::create(b, loc, value, ref);
  sim::SimRefStoreOp::create(b, loc, now, timeRef);
  sim::SimRefStoreOp::create(b, loc, encoded, stateRef);
  cf::BranchOp::create(b, loc, complete, ValueRange{integer(1, 1)});
}

LogicalResult lowerSupplyAccesses(
    sim::SimDesignOp design, ArrayRef<SupplyTableEntry> entries,
    llvm::function_ref<uint64_t(Location, StringRef, Type)> createStorage) {
  struct WriteHistory {
    uint64_t time, state;
  };
  llvm::DenseMap<uint64_t, WriteHistory> writeHistory;
  SmallVector<Operation *> accesses;
  design.walk([&](Operation *op) {
    if (isa<sim::SimSupplyControlOp, sim::SimSupplyStateSetOp,
            sim::SimSupplyReadOp>(op))
      accesses.push_back(op);
  });
  for (auto *op : accesses) {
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
    auto storageRef = [&](Type type, uint64_t id) -> Value {
      auto reference = sim::RefType::get(b.getContext(), type);
      return sim::SimContextStorageOp::create(b, loc, reference, context, id);
    };
    std::map<uint64_t, Block *> matches;
    b.setInsertionPointToEnd(lookup);
    for (const auto &item : entries) {
      Block *next = block();
      Block *matched = error;
      // Queries sample every root, including a protected computed output
      // (11.2.3.2.6). Write permissions must not hide such read-only aliases.
      if (!writing || item.writable) {
        auto [found, inserted] = matches.try_emplace(item.storage, nullptr);
        if (inserted)
          found->second = block();
        matched = found->second;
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
    for (auto [id, matched] : matches) {
      b.setInsertionPointToEnd(matched);
      Value ref = storageRef(b.getI64Type(), id);
      if (!writing) {
        // 11.2.3.2.1/.6 sample UPF_CURRENT_VALUE. Like an ordinary HDL read,
        // this does not synchronously run a pending switch propagation process
        // (9.2.3) or establish a deferred object mirror (11.2.3.4).
        Value value = sim::SimRefLoadOp::create(b, loc, b.getI64Type(), ref);
        cf::BranchOp::create(b, loc, done, ValueRange{value});
        continue;
      }
      if (changingStateOnly) {
        // IEEE 1801-2018 11.2.3.3.7 (upf.txt:21255-21259) uses one
        // cycle. IEEE 1800-2023 calls the timestamp-zero slot a simulation
        // cycle (lrm-2023.txt:74426), so check all regions at this timestamp.
        // The rule applies to set_supply_state and set_power_state
        // (upf.txt:21259,21409,22803,22822,22842). supply_on and supply_off
        // use the ordinary voltage writer and do not enter this history.
        // Use the resolved root so aliases share the same record.
        auto found = writeHistory.find(id);
        if (found == writeHistory.end()) {
          std::string label = "__upf_supply_state_write." + std::to_string(id);
          auto timeID = createStorage(loc, label + ".time", b.getI64Type());
          auto stateID = createStorage(loc, label + ".state", b.getI32Type());
          found =
              writeHistory.try_emplace(id, WriteHistory{timeID, stateID}).first;
        }
        Value timeRef = storageRef(b.getI64Type(), found->second.time);
        Value stateRef = storageRef(b.getI32Type(), found->second.state);
        writeSupplyState(b, loc, context, ref, state, timeRef, stateRef,
                         conflict, done);
        continue;
      }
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
      sim::SimRefStoreOp::create(b, loc, value, ref);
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
