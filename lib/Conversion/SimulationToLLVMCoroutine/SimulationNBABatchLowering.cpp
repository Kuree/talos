//===- SimulationNBABatchLowering.cpp - Certified private NBA regions -----===//

#include "NativeStateAccess.h"
#include "SimulationEvalReadySet.h"
#include "mlir/IR/Dominance.h"
#include "mlir/Interfaces/FunctionInterfaces.h"
#include "mlir/Transforms/Mem2Reg.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Runtime/Runtime.h"
#include <map>

using namespace mlir;
namespace talos::detail {
/// Declare the runtime entry points a specialized NBA batch calls.
void declareSpecializedNBABatchRuntime(ModuleOp module) {
  declareNativeRuntimes(module, {NativeRuntimeEntry::StaticNbaBatchGuard,
                                 NativeRuntimeEntry::StaticNbaBarrierGuard,
                                 NativeRuntimeEntry::StaticNbaBatchWordGuard,
                                 NativeRuntimeEntry::StaticNbaPrefixGuard,
                                 NativeRuntimeEntry::StaticNbaBatchKnownness,
                                 NativeRuntimeEntry::StaticNbaBatchFinish,
                                 NativeRuntimeEntry::StaticNbaBarrierFinish});
  if (native::has<native::CheckWakeups>(module))
    declareNativeRuntime(module, NativeRuntimeEntry::StaticNbaCheckBatch);
}

namespace {
// Each generated commit uses constant storage offsets and consumer masks.
// Dirty bits predicate bounded runs of roots; no actor runs inside this region.
class BatchLowering {
public:
  explicit BatchLowering(schedule::NativeNBABatchOp op)
      : op(op), layout(op.getLayoutAttr()), b(op), loc(op.getLoc()),
        module(op->getParentOfType<ModuleOp>()), i64(b.getI64Type()),
        i32(b.getI32Type()), ptr(LLVM::LLVMPointerType::get(b.getContext())) {}

  void run(bool declareRuntime) {
    auto function = op->getParentOfType<FunctionOpInterface>();
    Block *entry = op->getBlock();
    done = entry->splitBlock(Block::iterator(op));
    b.setInsertionPointToEnd(entry);
    Value status = llvmConstant(b, loc, i32, TALOS_RT_OK);
    op.getStatus().replaceAllUsesWith(status);
    if (declareRuntime)
      declareSpecializedNBABatchRuntime(module);
    StringRef guardName =
        op.getBarrierLocal()
            ? getNativeRuntimeSymbol(NativeRuntimeEntry::StaticNbaBarrierGuard)
            : getNativeRuntimeSymbol(NativeRuntimeEntry::StaticNbaBatchGuard);
    SmallVector<Value> guardArgs{op.getExecutionContext(), address(layout.getPlan()),
                                 op.getBarrier()};
    auto roots = op.getBody().getOps<schedule::NativeNBACommitOp>();
    if (!roots.empty() &&
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module)) {
      uint32_t word = (*roots.begin()).getRoot() / 64;
      uint64_t mask = 0;
      uint32_t lastRoot = 0;
      bool oneWord = true;
      for (auto root : roots) {
        uint32_t index = root.getRoot();
        lastRoot = std::max(lastRoot, index);
        mask |= uint64_t{1} << (index % 64);
        oneWord &= index / 64 == word;
      }
      if (oneWord) {
        guardName =
            getNativeRuntimeSymbol(NativeRuntimeEntry::StaticNbaBatchWordGuard);
        guardArgs.append(
            {llvmConstant(b, loc, i32, word), c(mask),
             llvmConstant(b, loc, i32, op.getBarrierLocal() ? 1 : 0)});
      } else {
        guardName =
            getNativeRuntimeSymbol(NativeRuntimeEntry::StaticNbaPrefixGuard);
        guardArgs.append(
            {llvmConstant(b, loc, i32, lastRoot),
             llvmConstant(b, loc, i32, op.getBarrierLocal() ? 1 : 0)});
      }
    }
    Value guard = call(guardName, i32, guardArgs);
    Block *start = block();
    cf::CondBranchOp::create(b, loc, ne(guard, llvmConstant(b, loc, i32, 0)),
                             start, done);
    b.setInsertionPointToStart(start);
    stages = scratch();
    commits = scratch();
    changed = scratch();
    store(c(0), stages);
    store(c(0), commits);
    store(c(0), changed);
    valuePlane = base(layout.getValue());
    unknownPlane = base(layout.getUnknown());
    dirty = IndexWords(*this, layout.getDirty());
    summary = IndexWords(*this, layout.getSummary());
    std::map<uint32_t, SmallVector<schedule::NativeNBACommitOp>> words;
    for (auto commit : op.getBody().getOps<schedule::NativeNBACommitOp>()) {
      words[commit.getRoot() / 64].push_back(commit);
      for (auto consumer : commit.getLayoutAttr()
                               .getConsumers()
                               .getAsRange<schedule::NBAConsumerAttr>())
        ready.try_emplace(consumer.getBit() / 64);
    }
    for (auto &[word, slot] : ready) {
      slot = scratch();
      store(c(0), slot);
    }
    for (auto &[word, roots] : words) {
      uint64_t eligible = 0;
      for (auto root : roots)
        eligible |= uint64_t{1} << (root.getRoot() % 64);
      IndexWord dirtyAddress = dirty.at(word);
      Value pending = band(load(dirtyAddress), c(eligible));
      // No admitted root in this word has an update at this barrier. Leave
      // both the leaf and its summary alone, including non-batch owners.
      Block *wordBody = block(), *wordDone = block();
      cf::CondBranchOp::create(b, loc, ne(pending, c(0)), wordBody, wordDone);
      b.setInsertionPointToStart(wordBody);
      if (native::has<native::CheckWakeups>(module)) {
        Value index = llvmConstant(b, loc, i32, word);
        call(getNativeRuntimeSymbol(NativeRuntimeEntry::StaticNbaCheckBatch),
             Type{}, {op.getExecutionContext(), index, pending});
      }
      Value consumed = scratch();
      store(c(0), consumed);
      // Avoid an indirect branch through a potentially large commit body for
      // every dirty root. Test eight neighboring bits at a time, then visit
      // only that bounded run in ascending root order. Empty runs do no work.
      for (unsigned first = 0; first < 64; first += 8) {
        uint64_t group = eligible & (uint64_t{0xff} << first);
        if (!group)
          continue;
        Block *body = block(), *next = block();
        cf::CondBranchOp::create(b, loc, ne(band(pending, c(group)), c(0)),
                                 body, next);
        b.setInsertionPointToStart(body);
        for (auto root : roots) {
          uint64_t bit = uint64_t{1} << (root.getRoot() % 64);
          if (!(group & bit))
            continue;
          Block *write = block(), *after = block();
          cf::CondBranchOp::create(b, loc, ne(band(pending, c(bit)), c(0)),
                                   write, after);
          b.setInsertionPointToStart(write);
          emitRoot(root.getLayoutAttr());
          // A mixed NBA/Re-NBA accumulator can remain staged after fixed
          // slots commit. Preserve its dirty bit for the later barrier.
          Value retained = c(0);
          if (auto acc = root.getLayoutAttr().getAccumulator()) {
            // This tests remaining captures after emitRoot, unlike the
            // entry validity test. LRM 4.9.4/10.4.2: consume each capture
            // exactly once, while retaining a later event-region form.
            auto stillPending = schedule::NativeNBAAccumulatorLoadOp::create(
                b, loc, i32, accumulator(acc), NBAField::Valid, 0, 4);
            stillPending.setPendingRoot(root.getRoot());
            retained = resize(stillPending, i64);
          } else if (auto bank = root.getLayoutAttr().getBank()) {
            // A change of X/Z bits left the whole capture for the runtime.
            retained = resize(load32(address(bank.getValid())), i64);
          }
          store(bor(load(consumed), select(ne(retained, c(0)), c(0), c(bit))),
                consumed);
          cf::BranchOp::create(b, loc, after);
          b.setInsertionPointToStart(after);
        }
        cf::BranchOp::create(b, loc, next);
        b.setInsertionPointToStart(next);
      }
      // No actor or observer callback runs inside a guarded batch. Clear
      // the consumed bits together, preserving other roots and later regions.
      store(band(load(dirtyAddress), bxor(load(consumed), c(UINT64_MAX))),
            dirtyAddress);
      // Clear only this leaf's summary bit, and only if all owners consumed it.
      IndexWord summaryAddress = summary.at(word / 64);
      Value previous = load(summaryAddress);
      store(select(ne(load(dirtyAddress), c(0)), previous,
                   band(previous, c(~(uint64_t{1} << (word % 64))))),
            summaryAddress);
      cf::BranchOp::create(b, loc, wordDone);
      b.setInsertionPointToStart(wordDone);
    }
    Value pending = c(0);
    if (!ready.empty()) {
      EvalReadySetLayout readyLayout(layout.getCapacity());
      for (auto &[word, scratch] : ready) {
        Value mask = load(scratch);
        schedule::NativeReadyUpdateOp::create(
            b, loc, schedule::ReadySet::Ingress, mask, readyLayout.capacity,
            word, /*consume=*/false);
        pending = bor(pending, mask);
      }
    }
    Value wasChanged = load(changed);
    Value prior = load32(op.getChanged());
    LLVM::StoreOp::create(b, loc, bor(prior, resize(ne(wasChanged, c(0)), i32)),
                          op.getChanged(), 4);
    call(
        op.getBarrierLocal()
            ? getNativeRuntimeSymbol(NativeRuntimeEntry::StaticNbaBarrierFinish)
            : getNativeRuntimeSymbol(NativeRuntimeEntry::StaticNbaBatchFinish),
        {},
        {op.getExecutionContext(), load(stages), load(commits),
         resize(ne(pending, c(0)), i32)});
    cf::BranchOp::create(b, loc, done);
    op.erase();
    // These slots express region-local accounting and pending consumers, never
    // ABI state. Expose their SSA form now rather than carrying artificial
    // memory traffic through the rest of the MLIR pipeline.
    if (function && !allocations.empty()) {
      b.setInsertionPointToStart(&function.getFunctionBody().front());
      DominanceInfo dominance(function);
      (void)tryToPromoteMemorySlots(allocations, b,
                                    DataLayout::closest(function), dominance);
    }
  }

private:
  Value scratch() {
    Value slot = entryAlloca(b, loc, i64, 1, 8);
    allocations.push_back(
        cast<PromotableAllocationOpInterface>(slot.getDefiningOp()));
    return slot;
  }
  Block *block() {
    auto *result = new Block;
    done->getParent()->getBlocks().insert(Region::iterator(done), result);
    return result;
  }
  Value c(uint64_t n) { return llvmConstant(b, loc, i64, n); }
  Value address(FlatSymbolRefAttr name) {
    return LLVM::AddressOfOp::create(b, loc, ptr, name.getValue());
  }
  Value accumulator(FlatSymbolRefAttr name) {
    return schedule::NativeNBAAccumulatorAddressOp::create(b, loc,
                                                           name.getValue());
  }
  Value loadField(Value record, NBAField field, uint64_t offset = 0) {
    return schedule::NativeNBAAccumulatorLoadOp::create(b, loc, i64, record,
                                                        field, offset, 8);
  }
  void storeField(Value value, Value record, NBAField field,
                  uint64_t offset = 0) {
    schedule::NativeNBAAccumulatorStoreOp::create(b, loc, value, record, field,
                                                  offset, 8);
  }
  Value load(Value addr) { return LLVM::LoadOp::create(b, loc, i64, addr, 8); }
  // A word of the batch's readiness index: a typed index word when the layout
  // names the NBA readiness index, an LLVM word of another global otherwise.
  struct IndexWord {
    std::optional<schedule::NBAIndex> index;
    Value address;
    uint64_t word;
  };
  struct IndexWords {
    IndexWords() = default;
    IndexWords(BatchLowering &lowering, FlatSymbolRefAttr global)
        : index(schedule::getNBAIndexOfGlobal(global.getValue())) {
      if (!index)
        base = lowering.address(global);
      this->lowering = &lowering;
    }
    IndexWord at(uint64_t word) {
      if (index)
        return {index, Value(), word};
      return {index, byteGEP(lowering->b, lowering->loc, base, word * 8), word};
    }
    BatchLowering *lowering = nullptr;
    std::optional<schedule::NBAIndex> index;
    Value base;
  };
  Value load(const IndexWord &word) {
    return word.index ? Value(loadNBAIndex(b, loc, *word.index, word.word))
                      : load(word.address);
  }
  void store(Value value, const IndexWord &word) {
    if (word.index)
      storeNBAIndex(b, loc, value, *word.index, word.word);
    else
      store(value, word.address);
  }
  Value load32(Value addr) {
    return LLVM::LoadOp::create(b, loc, i32, addr, 4);
  }
  void store(Value value, Value addr) {
    LLVM::StoreOp::create(b, loc, value, addr, 8);
  }
  Value band(Value a, Value d) { return arith::AndIOp::create(b, loc, a, d); }
  Value bor(Value a, Value d) { return arith::OrIOp::create(b, loc, a, d); }
  Value bxor(Value a, Value d) { return arith::XOrIOp::create(b, loc, a, d); }
  Value ne(Value a, Value d) {
    return arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne, a, d);
  }
  Value select(Value p, Value a, Value d) {
    return arith::SelectOp::create(b, loc, p, a, d);
  }
  Value add(Value a, Value d) { return arith::AddIOp::create(b, loc, a, d); }
  Value sub(Value a, Value d) { return arith::SubIOp::create(b, loc, a, d); }
  Value resize(Value value, Type target) {
    auto from = cast<IntegerType>(value.getType()).getWidth();
    auto to = cast<IntegerType>(target).getWidth();
    if (from == to)
      return value;
    return from < to ? Value(LLVM::ZExtOp::create(b, loc, target, value))
                     : Value(LLVM::TruncOp::create(b, loc, target, value));
  }
  Value call(StringRef name, Type type, ValueRange args) {
    auto result =
        LLVM::CallOp::create(b, loc, type ? TypeRange{type} : TypeRange{},
                             SymbolRefAttr::get(b.getContext(), name), args);
    return type ? result.getResult() : Value{};
  }
  void increment(Value ptr, Value n) { store(add(load(ptr), n), ptr); }
  static uint64_t mask(unsigned width) {
    return width == 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
  }
  Value widthMask(Value width) {
    return arith::ShRUIOp::create(b, loc, c(UINT64_MAX),
                                  band(sub(c(64), width), c(63)));
  }
  /// A layout global: a canonical state plane, accessed through typed state
  /// operations, or any other global, accessed through its address.
  struct PlaneBase {
    std::optional<schedule::StatePlane> plane;
    Value address;
  };
  PlaneBase base(FlatSymbolRefAttr name) {
    if (auto plane = schedule::getStatePlaneOfGlobal(name.getValue()))
      return {*plane, Value()};
    return {std::nullopt, address(name)};
  }
  // Avoid widening the canonical state or losing adjacent packed bits.
  struct Plane {
    /// The global and the window's dynamic or static byte offset.
    PlaneBase base;
    Value dynamicByte;
    uint64_t staticByte;
    /// The window's bits, and the first wanted one's position: none for zero.
    Value packed, shift;
    IntegerType type;
  };
  Value windowAddress(const PlaneBase &base, Value dynamicByte,
                      uint64_t staticByte) {
    Value byte = dynamicByte ? dynamicByte : c(staticByte);
    return LLVM::GEPOp::create(b, loc, ptr, b.getI8Type(), base.address,
                               ValueRange{byte});
  }
  Plane plane(const PlaneBase &base, Value offset,
              std::optional<uint64_t> fixed, unsigned width) {
    Value byte, shift;
    uint64_t staticByte = 0;
    unsigned bits;
    if (fixed) {
      staticByte = *fixed / 8;
      if (*fixed % 8)
        shift = c(*fixed % 8);
      bits = ((*fixed % 8 + width + 7) / 8) * 8;
    } else {
      byte = arith::ShRUIOp::create(b, loc, offset, c(3));
      shift = band(offset, c(7));
      // Native state planes carry eight padding bytes for packed accesses.
      bits = 72;
    }
    auto type = b.getIntegerType(bits);
    Value packed =
        base.plane
            ? Value(schedule::NativeStateLoadOp::create(
                  b, loc, type, *base.plane, byte, staticByte, 1))
            : Value(LLVM::LoadOp::create(
                  b, loc, type, windowAddress(base, byte, staticByte), 1));
    if (shift)
      shift = resize(shift, type);
    return {base, byte, staticByte, packed, shift, type};
  }
  /// Whether a write under `writeMask` replaces the whole window.
  static bool replaces(const Plane &p, Value writeMask) {
    APInt bits;
    return !p.shift && p.type.getWidth() <= 64 &&
           matchPattern(writeMask, m_ConstantInt(&bits)) &&
           bits.countr_one() >= p.type.getWidth();
  }
  Value unpack(const Plane &p, Value writeMask) {
    if (replaces(p, writeMask))
      return resize(p.packed, i64);
    Value bits = p.packed;
    if (p.shift)
      bits = arith::ShRUIOp::create(b, loc, bits, p.shift);
    return band(resize(bits, i64), writeMask);
  }
  Value position(const Plane &p, Value bits) {
    bits = resize(bits, p.type);
    return p.shift ? Value(arith::ShLIOp::create(b, loc, bits, p.shift)) : bits;
  }
  /// Write `value`, which has no bit outside `writeMask`.
  void pack(const Plane &p, Value value, Value writeMask) {
    if (replaces(p, writeMask))
      return storeWindow(p, resize(value, p.type));
    Value positioned = position(p, writeMask);
    Value inverse = arith::XOrIOp::create(
        b, loc, positioned,
        LLVM::ConstantOp::create(
            b, loc, p.type,
            IntegerAttr::get(p.type, APInt::getAllOnes(p.type.getWidth()))));
    Value kept = band(p.packed, inverse);
    storeWindow(p, bor(kept, position(p, value)));
  }
  void storeWindow(const Plane &p, Value next) {
    if (p.base.plane)
      schedule::NativeStateStoreOp::create(b, loc, next, *p.base.plane,
                                           p.dynamicByte, p.staticByte, 1);
    else
      LLVM::StoreOp::create(
          b, loc, next, windowAddress(p.base, p.dynamicByte, p.staticByte), 1);
  }
  Value commitChunk(Value offset, std::optional<uint64_t> fixed,
                    unsigned maxWidth, Value width, Value writeMask,
                    Value value, Value unknown, Value transient = {}) {
    Plane vp = plane(valuePlane, offset, fixed, maxWidth);
    Plane up = plane(unknownPlane, offset, fixed, maxWidth);
    Value oldValue = unpack(vp, writeMask), oldUnknown = unpack(up, writeMask);
    Value newValue = band(value, writeMask),
          newUnknown = band(unknown, writeMask);
    Value unknownChange = bxor(oldUnknown, newUnknown);
    Value difference = bor(bxor(oldValue, newValue), unknownChange);
    Value observed =
        transient ? bor(difference, band(transient, writeMask)) : difference;
    store(bor(load(changed), observed), changed);
    Block *write = block(), *after = block();
    cf::CondBranchOp::create(b, loc, ne(difference, c(0)), write, after);
    b.setInsertionPointToStart(write);
    pack(vp, newValue, writeMask);
    Block *notify = block();
    cf::CondBranchOp::create(b, loc, ne(unknownChange, c(0)), notify, after);
    b.setInsertionPointToStart(notify);
    // A value-only transition leaves the canonical unknown bits intact.
    // Publish both planes before notifying any promotion certificate.
    pack(up, newUnknown, writeMask);
    call(getNativeRuntimeSymbol(NativeRuntimeEntry::StaticNbaBatchKnownness),
         {}, {op.getExecutionContext(), offset, width, oldUnknown, newUnknown});
    cf::BranchOp::create(b, loc, after);
    b.setInsertionPointToStart(after);
    return observed;
  }
  void activate(schedule::NBACommitLayoutAttr root, Value local, Value width,
                Value observed, std::optional<uint64_t> fixed = {}) {
    // Fold consumers sharing one output word and one watched range. LLVM can
    // then union constant destinations without repeated ReadySet maintenance.
    std::map<std::tuple<uint64_t, uint64_t, uint32_t>, uint64_t> groups;
    for (auto consumer :
         root.getConsumers().getAsRange<schedule::NBAConsumerAttr>())
      groups[{consumer.getLow(), consumer.getWidth(),
              consumer.getBit() / 64}] |= uint64_t{1}
                                          << (consumer.getBit() % 64);
    for (auto &[key, bits] : groups) {
      auto [low, count, word] = key;
      Value selected;
      if (fixed) {
        uint64_t first = std::max(low, *fixed),
                 last = std::min(low + count, *fixed + 64);
        if (first >= last)
          continue;
        selected = band(observed, c(mask(last - first) << (first - *fixed)));
      } else {
        Value first = arith::MaxUIOp::create(b, loc, local, c(low));
        Value last =
            arith::MinUIOp::create(b, loc, add(local, width), c(low + count));
        Value overlap = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ugt,
                                              last, first);
        Value shifted = arith::ShRUIOp::create(b, loc, observed,
                                               band(sub(first, local), c(63)));
        selected =
            select(overlap, band(shifted, widthMask(sub(last, first))), c(0));
      }
      Value scratch = ready.at(word);
      store(bor(load(scratch), select(ne(selected, c(0)), c(bits), c(0))),
            scratch);
    }
  }
  /// Commit a whole-value change bank. All words change before any consumer
  /// runs, and each consumer wakes on its bits of the difference, joined with
  /// the round trips of overwritten captures (IEEE 1800-2023 4.6(b), 9.4.2).
  /// A capture that changes X/Z bits is left for the runtime commit that
  /// follows the batch, which maintains the promotion certificates.
  void emitBank(schedule::NBACommitLayoutAttr root,
                schedule::NBABankLayoutAttr bank) {
    uint64_t words = root.getWidth() / 64, tail = root.getWidth() % 64;
    uint64_t byte = root.getOffset() / 8,
             tailBit = root.getOffset() + words * 64;
    auto type = VectorType::get({int64_t(words)}, i64);
    auto loadState = [&](const PlaneBase &base) -> Value {
      return base.plane
                 ? Value(schedule::NativeStateLoadOp::create(
                       b, loc, type, *base.plane, Value(), byte, 1))
                 : Value(LLVM::LoadOp::create(
                       b, loc, type, windowAddress(base, Value(), byte), 1));
    };
    auto loadWords = [&](FlatSymbolRefAttr array) -> Value {
      return LLVM::LoadOp::create(b, loc, type, address(array), 8);
    };
    // Each operand is a statement: hosts evaluate arguments in different
    // orders.
    auto loadTail = [&](FlatSymbolRefAttr array) {
      Value word = load(byteGEP(b, loc, address(array), words * 8));
      return band(word, c(mask(tail)));
    };
    auto unpackTail = [&](const PlaneBase &base) {
      Plane word = plane(base, {}, tailBit, tail);
      return unpack(word, c(mask(tail)));
    };
    auto anyBit = [&](Value vector) -> Value {
      return LLVM::vector_reduce_or::create(b, loc, i64, vector);
    };
    Value valid = address(bank.getValid());
    Value state = load32(valid);
    Block *pending = block(), *write = block(), *next = block();
    cf::CondBranchOp::create(b, loc, ne(state, llvmConstant(b, loc, i32, 0)),
                             pending, next);
    b.setInsertionPointToStart(pending);
    if (auto unknown = bank.getUnknown()) {
      Value old = loadState(unknownPlane);
      Value difference = anyBit(bxor(old, loadWords(unknown)));
      if (tail) {
        Value oldTail = unpackTail(unknownPlane);
        difference = bor(difference, bxor(oldTail, loadTail(unknown)));
      }
      Block *known = block();
      cf::CondBranchOp::create(b, loc, ne(difference, c(0)), next, known);
      b.setInsertionPointToStart(known);
    }
    LLVM::StoreOp::create(b, loc, llvmConstant(b, loc, i32, 0), valid, 4);
    increment(stages, c(words + (tail != 0)));
    increment(commits, c(words + (tail != 0)));
    // A first capture leaves the transient words of an earlier one behind.
    Value first = arith::CmpIOp::create(
        b, loc, arith::CmpIPredicate::eq, state,
        llvmConstant(b, loc, i32, TALOS_RT_NBA_WHOLE_PENDING));
    Value values = loadWords(bank.getValue());
    Value changes = bxor(loadState(valuePlane), values);
    Value none = LLVM::ConstantOp::create(
        b, loc, type, DenseElementsAttr::get(type, uint64_t{0}));
    changes = bor(changes, select(first, none, loadWords(bank.getTransient())));
    Value observed = anyBit(changes);
    Value tailValue, tailChanges;
    if (tail) {
      tailValue = loadTail(bank.getValue());
      tailChanges = bxor(unpackTail(valuePlane), tailValue);
      Value zero = c(0);
      tailChanges =
          bor(tailChanges, select(first, zero, loadTail(bank.getTransient())));
      observed = bor(observed, tailChanges);
    }
    store(bor(load(changed), observed), changed);
    cf::CondBranchOp::create(b, loc, ne(observed, c(0)), write, next);
    b.setInsertionPointToStart(write);
    if (valuePlane.plane)
      schedule::NativeStateStoreOp::create(b, loc, values, *valuePlane.plane,
                                           Value(), byte, 1);
    else
      LLVM::StoreOp::create(b, loc, values,
                            windowAddress(valuePlane, Value(), byte), 1);
    if (tail) {
      Plane word = plane(valuePlane, {}, tailBit, tail);
      pack(word, tailValue, c(mask(tail)));
    }
    std::map<std::pair<uint64_t, uint64_t>, std::map<uint32_t, uint64_t>>
        ranges;
    for (auto consumer :
         root.getConsumers().getAsRange<schedule::NBAConsumerAttr>())
      ranges[{consumer.getLow(), consumer.getLow() + consumer.getWidth()}]
            [consumer.getBit() / 64] |= uint64_t{1} << (consumer.getBit() % 64);
    for (auto &[range, bits] : ranges) {
      auto [low, high] = range;
      Value selected;
      if (low == 0 && high == root.getWidth()) {
        selected = observed;
      } else {
        for (uint64_t word = low / 64; word * 64 < high; ++word) {
          uint64_t begin = std::max(low, word * 64) - word * 64;
          uint64_t end = std::min<uint64_t>(high - word * 64, 64);
          Value lane = word == words ? tailChanges
                                     : Value(LLVM::ExtractElementOp::create(
                                           b, loc, changes, c(word)));
          if (begin || end != 64)
            lane = band(lane, c(mask(end - begin) << begin));
          selected = selected ? bor(selected, lane) : lane;
        }
      }
      Value woken = ne(selected, c(0));
      for (auto &[word, owners] : bits) {
        Value old = load(ready.at(word)), wakes = c(owners);
        store(bor(old, select(woken, wakes, c(0))), ready.at(word));
      }
    }
    cf::BranchOp::create(b, loc, next);
    b.setInsertionPointToStart(next);
  }
  void emitRoot(schedule::NBACommitLayoutAttr root) {
    if (auto bank = root.getBank())
      return emitBank(root, bank);
    for (auto slot :
         root.getSlots().getAsRange<schedule::NBASlotLayoutAttr>()) {
      Value valid = address(slot.getValid());
      Block *pending = block(), *next = block();
      cf::CondBranchOp::create(b, loc,
                               ne(load32(valid), llvmConstant(b, loc, i32, 0)),
                               pending, next);
      b.setInsertionPointToStart(pending);
      LLVM::StoreOp::create(b, loc, llvmConstant(b, loc, i32, 0), valid, 4);
      if (auto fixed = slot.getConstantOffset()) {
        uint64_t local = fixed.getValue().getZExtValue();
        uint64_t offset = root.getOffset() + local;
        Value position = c(offset);
        Value width = c(slot.getWidth());
        Value lanes = c(mask(slot.getWidth()));
        Value value = load(address(slot.getValue()));
        Value unknown = load(address(slot.getUnknown()));
        Value observed = commitChunk(position, offset, slot.getWidth(), width,
                                     lanes, value, unknown);
        Value start = c(local);
        activate(root, start, width, observed, local);
        increment(stages, c(1));
        increment(commits, c(1));
        cf::BranchOp::create(b, loc, next);
        b.setInsertionPointToStart(next);
        continue;
      }
      Value requested = load(address(slot.getOffset()));
      Value negative = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::slt,
                                             requested, c(0));
      Value source = select(negative, sub(c(0), requested), c(0));
      Value destination = select(negative, c(0), requested);
      Value inRange =
          band(arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ult, source,
                                     c(slot.getWidth())),
               arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ult,
                                     destination, c(root.getWidth())));
      Block *write = block();
      cf::CondBranchOp::create(b, loc, inRange, write, next);
      b.setInsertionPointToStart(write);
      Value width =
          arith::MinUIOp::create(b, loc, sub(c(slot.getWidth()), source),
                                 sub(c(root.getWidth()), destination));
      Value value = arith::ShRUIOp::create(
          b, loc, load(address(slot.getValue())), source);
      Value unknown = arith::ShRUIOp::create(
          b, loc, load(address(slot.getUnknown())), source);
      Value offset = add(c(root.getOffset()), destination);
      Value observed = commitChunk(offset, {}, slot.getWidth(), width,
                                   widthMask(width), value, unknown);
      activate(root, destination, width, observed);
      increment(stages, c(1));
      increment(commits, c(1));
      cf::BranchOp::create(b, loc, next);
      b.setInsertionPointToStart(next);
    }
    if (auto symbol = root.getAccumulator()) {
      Value acc = accumulator(symbol);
      Value valid = schedule::NativeNBAAccumulatorLoadOp::create(
          b, loc, i32, acc, NBAField::Valid, 0, 4);
      Value region = schedule::NativeNBAAccumulatorLoadOp::create(
          b, loc, i32, acc, NBAField::ExecRegion, 0, 4);
      Value selected =
          band(ne(valid, llvmConstant(b, loc, i32, 0)),
               arith::CmpIOp::create(b, loc, arith::CmpIPredicate::eq, region,
                                     op.getBarrier()));
      Block *write = block(), *next = block();
      cf::CondBranchOp::create(b, loc, selected, write, next);
      b.setInsertionPointToStart(write);
      for (uint64_t local = 0; local < root.getWidth(); local += 64) {
        unsigned width = std::min<uint64_t>(64, root.getWidth() - local);
        uint64_t word = local / 64;
        Value stagedMask = loadField(acc, NBAField::WriteMask, word * 8);
        Value writeMask = band(stagedMask, c(mask(width)));
        Value value = loadField(acc, NBAField::Value, word * 8);
        Value unknown = loadField(acc, NBAField::Unknown, word * 8);
        Value transient = loadField(acc, NBAField::Transient, word * 8);
        Value chunkOffset = c(root.getOffset() + local);
        Value observed =
            commitChunk(chunkOffset, root.getOffset() + local, width, c(width),
                        writeMask, value, unknown, transient);
        Value chunkLocal = c(local);
        activate(root, chunkLocal, c(width), observed, local);
        storeField(c(0), acc, NBAField::WriteMask, word * 8);
        storeField(c(0), acc, NBAField::Transient, word * 8);
        if (root.getWidth() > 64) {
          increment(stages,
                    resize(ne(band(writeMask, c(UINT32_MAX)), c(0)), i64));
          increment(
              stages,
              resize(ne(arith::ShRUIOp::create(b, loc, writeMask, c(32)), c(0)),
                     i64));
        }
      }
      if (root.getWidth() <= 64)
        increment(stages, c(1));
      increment(commits, c(1));
      schedule::NativeNBAAccumulatorStoreOp::create(
          b, loc, llvmConstant(b, loc, i32, 0), acc, NBAField::Valid, 0, 4);
      cf::BranchOp::create(b, loc, next);
      b.setInsertionPointToStart(next);
    }
  }
  schedule::NativeNBABatchOp op;
  schedule::NBABatchLayoutAttr layout;
  OpBuilder b;
  Location loc;
  ModuleOp module;
  IntegerType i64, i32;
  LLVM::LLVMPointerType ptr;
  Block *done = nullptr;
  PlaneBase valuePlane, unknownPlane;
  IndexWords dirty, summary;
  Value stages, commits, changed;
  std::map<uint32_t, Value> ready;
  SmallVector<PromotableAllocationOpInterface> allocations;
};
} // namespace
void lowerSpecializedNBABatch(schedule::NativeNBABatchOp op,
                              bool declareRuntime) {
  BatchLowering(op).run(declareRuntime);
}
} // namespace talos::detail
