//===- NativeUnknownWrites.cpp - Where native code may write X/Z ----------===//

#include "NativeUnknownWrites.h"
#include "NativeRuntimeCalls.h"
#include "NativeStateAccess.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/FunctionInterfaces.h"

using namespace mlir;

namespace talos::detail {

void NativeUnknownWrites::Writes::add(const Writes &other) {
  everywhere |= other.everywhere;
  if (everywhere) {
    ranges.clear();
    return;
  }
  llvm::append_range(ranges, other.ranges);
  llvm::sort(ranges);
  ranges.erase(llvm::unique(ranges), ranges.end());
}

bool NativeUnknownWrites::Writes::meets(
    ArrayRef<NativePromotionRange> tested) const {
  if (tested.empty())
    return false;
  if (everywhere)
    return true;
  return llvm::any_of(ranges, [&](auto range) {
    return llvm::any_of(tested, [&](const NativePromotionRange &test) {
      return range.first < test.bitOffset + test.bitWidth &&
             test.bitOffset < range.second;
    });
  });
}

/// Whether `value` sets no bit, except, with `kept`, those that a load at the
/// place of this store found set. An update of some bits of a word writes the
/// others back.
static bool isZeroOrKept(Value value, schedule::NativeStateStoreOp kept,
                         unsigned depth = 0) {
  if (matchPattern(value, m_Zero()))
    return true;
  Operation *operation = value.getDefiningOp();
  if (!operation || depth == 16)
    return false;
  if (isa<LLVM::ZeroOp>(operation))
    return true;
  auto operand = [&](unsigned index, schedule::NativeStateStoreOp state) {
    return isZeroOrKept(operation->getOperand(index), state, depth + 1);
  };
  if (auto load = dyn_cast<schedule::NativeStateLoadOp>(operation))
    return kept && load.getPlane() == schedule::StatePlane::Unknown &&
           load.getStaticOffset() == kept.getStaticOffset() &&
           load.getDynamicOffset() == kept.getDynamicOffset();
  if (isa<LLVM::AndOp, arith::AndIOp>(operation))
    return operand(0, kept) || operand(1, kept);
  if (isa<LLVM::OrOp, arith::OrIOp, LLVM::XOrOp, arith::XOrIOp>(operation))
    return operand(0, kept) && operand(1, kept);
  if (isa<LLVM::SelectOp, arith::SelectOp>(operation))
    return operand(1, kept) && operand(2, kept);
  if (isa<LLVM::ZExtOp, arith::ExtUIOp, LLVM::TruncOp, arith::TruncIOp>(
          operation))
    return operand(0, kept);
  // These move bits.
  if (isa<LLVM::ShlOp, arith::ShLIOp, LLVM::LShrOp, arith::ShRUIOp,
          LLVM::SExtOp, arith::ExtSIOp>(operation))
    return operand(0, {});
  return false;
}

NativeUnknownWrites::NativeUnknownWrites(ModuleOp module)
    : writableObservers(
          schedule::has<schedule::Field::EvalWritableVpi>(module)) {
  auto collect = [&](auto function) {
    functions.try_emplace(function.getSymName(), function.getOperation());
  };
  walkNativeFunctions<sim::SimFuncOp>(module, collect);
  walkNativeFunctions<func::FuncOp>(module, collect);
  walkNativeFunctions<LLVM::LLVMFuncOp>(module, collect);
}

const NativeUnknownWrites::Local &
NativeUnknownWrites::getLocal(Operation *function) {
  auto &local = locals[function];
  if (local)
    return *local;
  local = std::make_unique<Local>();
  Writes &writes = local->writes;
  auto everywhere = [&] { writes.everywhere = true; };
  auto isZero = [](Value value) {
    return matchPattern(value, m_Zero()) ||
           isa_and_nonnull<LLVM::ZeroOp>(value.getDefiningOp());
  };
  auto addBytes = [&](std::optional<uint64_t> offset, uint64_t bytes) {
    if (offset && *offset <= UINT64_MAX / 16 && bytes <= UINT64_MAX / 16)
      writes.ranges.emplace_back(*offset * 8, (*offset + bytes) * 8);
    else
      everywhere();
  };
  // A copy or fill of `bytes` at a window of the unknown plane.
  auto addBulk = [&](Value pointer, Value length) {
    APInt bytes;
    if (matchPattern(length, m_ConstantInt(&bytes)) &&
        bytes.getActiveBits() <= 60)
      addBytes(getConstantByteOffset(pointer), bytes.getZExtValue());
    else
      everywhere();
  };
  auto addUses = [&](Value pointer) {
    for (OpOperand &use : pointer.getUses()) {
      Operation *user = use.getOwner();
      bool destination = use.getOperandNumber() == 0;
      if (auto copy = dyn_cast<LLVM::MemcpyOp>(user)) {
        if (destination)
          addBulk(pointer, copy.getLen());
      } else if (auto move = dyn_cast<LLVM::MemmoveOp>(user)) {
        if (destination)
          addBulk(pointer, move.getLen());
      } else if (auto fill = dyn_cast<LLVM::MemsetOp>(user)) {
        if (!isZero(fill.getVal()))
          addBulk(pointer, fill.getLen());
      } else if (!isa<LLVM::LoadOp, LLVM::ICmpOp>(user)) {
        everywhere();
      }
    }
  };
  function->walk([&](Operation *operation) {
    if (operation == function || writes.everywhere)
      return;
    if (auto store = dyn_cast<schedule::NativeStateStoreOp>(operation)) {
      if (store.getPlane() != schedule::StatePlane::Unknown ||
          isZeroOrKept(store.getValue(), store))
        return;
      if (DenseI64ArrayAttr bits = store.getWrittenBitsAttr();
          bits && bits.size() == 2) {
        writes.ranges.emplace_back(bits[0], bits[0] + bits[1]);
        return;
      }
      if (std::optional<uint64_t> offset = store.getConstantOffset()) {
        Type type = store.getValue().getType();
        uint64_t bits = type.isIntOrFloat() ? type.getIntOrFloatBitWidth() : 0;
        if (auto vector = dyn_cast<VectorType>(type))
          bits = vector.getNumElements() * vector.getElementTypeBitWidth();
        return addBytes(bits ? offset : std::nullopt, (bits + 7) / 8);
      }
      if (DenseI64ArrayAttr window = store.getWindowAttr();
          window && window.size() == 2)
        return addBytes(window[0], window[1] - window[0]);
      return everywhere();
    }
    if (auto store = dyn_cast<schedule::NativeStateStoreHandleOp>(operation)) {
      if (store.getPlane() == schedule::StatePlane::Unknown &&
          !isZero(store.getValue()))
        everywhere();
      return;
    }
    if (auto store =
            dyn_cast<schedule::NativeStateStoreHandleBytesOp>(operation)) {
      if (store.getPlane() == schedule::StatePlane::Unknown)
        everywhere();
      return;
    }
    if (auto address = dyn_cast<schedule::NativeStateAddressOp>(operation)) {
      if (address.getPlane() == schedule::StatePlane::Unknown)
        addUses(address.getResult());
      return;
    }
    if (auto address =
            dyn_cast<schedule::NativeStateWindowAddressOp>(operation)) {
      if (address.getPlane() == schedule::StatePlane::Unknown)
        addUses(address.getResult());
      return;
    }
    // These publish what a store wrote. They write no state themselves.
    if (isa<schedule::NativeTransitionOp, schedule::NativeHandleTransitionOp,
            schedule::NativeHandleTransitionBytesOp>(operation)) {
      if (writableObservers)
        everywhere();
      return;
    }
    // These stage an update that a later commit makes.
    if (isa<schedule::NativeNBAStageOp, schedule::NativeNBAAccumulatorStoreOp,
            schedule::NativeNBAAccumulatorLoadOp,
            schedule::NativeNBAIndexStoreOp, schedule::NativeReadyUpdateOp,
            schedule::NativeReadyReadOp, schedule::NativeReadyWordLoadOp,
            schedule::NativeReadyWordStoreOp, schedule::NativeMaskLoadOp,
            schedule::NativeMaskStoreOp>(operation))
      return;
    // The note reads the state and writes none.
    if (callsNativeRuntime(operation,
                           NativeRuntimeEntry::ContextNoteGeneratedSleep))
      return;
    if (auto call = dyn_cast<CallOpInterface>(operation)) {
      auto callee =
          dyn_cast_if_present<SymbolRefAttr>(call.getCallableForCallee());
      if (callee && functions.contains(callee.getLeafReference()))
        local->callees.push_back(callee.getLeafReference().getValue());
      else
        everywhere();
      return;
    }
    if (operation->hasTrait<OpTrait::IsTerminator>() ||
        operation->hasTrait<OpTrait::HasRecursiveMemoryEffects>())
      return;
    auto effects = dyn_cast<MemoryEffectOpInterface>(operation);
    if (!effects)
      return everywhere();
    SmallVector<MemoryEffects::EffectInstance> instances;
    effects.getEffects(instances);
    for (const MemoryEffects::EffectInstance &effect : instances)
      if (isa<MemoryEffects::Write>(effect.getEffect()) &&
          isa<sim::StorageResource, sim::NetResource, sim::ExternalResource>(
              effect.getResource()))
        everywhere();
  });
  if (writes.everywhere)
    writes.ranges.clear();
  return *local;
}

const NativeUnknownWrites::Writes &
NativeUnknownWrites::of(StringRef function) {
  auto &closure = closures[function];
  if (closure)
    return *closure;
  auto result = std::make_unique<Writes>();
  llvm::SmallDenseSet<Operation *, 8> seen;
  SmallVector<StringRef> pending{function};
  while (!pending.empty() && !result->everywhere) {
    Operation *body = functions.lookup(pending.pop_back_val());
    // Publishing the X/Z that a store wrote changes proofs alone.
    if (body && schedule::has<schedule::Field::EvalStateMetadataOnly>(body))
      continue;
    if (!body || cast<FunctionOpInterface>(body).isExternal()) {
      result->everywhere = true;
      result->ranges.clear();
      continue;
    }
    if (!seen.insert(body).second)
      continue;
    const Local &local = getLocal(body);
    result->add(local.writes);
    llvm::append_range(pending, local.callees);
  }
  closure = std::move(result);
  return *closure;
}

} // namespace talos::detail
