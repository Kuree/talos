//===- ClockedGuardLayout.cpp - Event-guard arms of clocked kernels
//--------===//

#include "talos/LLVM/ClockedGuardLayout.h"
#include "talos/LLVM/ClockedKernelOutlining.h"
#include "talos/LLVM/FunctionRoles.h"
#include "talos/LLVM/WideIntegerVectorization.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ProfDataUtils.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/KnownBits.h"

#include <algorithm>

using namespace llvm;

namespace talos {

namespace {
struct LayoutBits {
  KnownBits bits;
  unsigned weight;
};

struct ResetBit {
  uint64_t offset;
  bool high;
  unsigned weight;
};

/// The two attributes distinguish the state allocation from the immutable
/// pointer that native code may use to reach it. No signal name is involved.
static SmallVector<ResetBit> readResetBits(const GlobalVariable &global) {
  SmallVector<ResetBit> bits;
  bool base = global.getValueType()->isPointerTy();
  if (base && !global.isConstant())
    return bits;
  auto *array = dyn_cast<ArrayType>(global.getValueType());
  if (!base && (!array || !array->getElementType()->isIntegerTy(8)))
    return bits;
  for (Attribute attr : global.getAttributes()) {
    if (!attr.isStringAttribute())
      continue;
    StringRef key = attr.getKindAsString();
    if (!key.consume_front(base ? kNBAResetBaseBit : kNBAResetBit))
      continue;
    uint64_t offset;
    int strength;
    if (key.empty() || key.getAsInteger(10, offset) ||
        attr.getValueAsString().getAsInteger(10, strength) ||
        strength < -1024 || strength > 1024 || std::abs(strength) < 2 ||
        (!base && offset / 8 >= array->getNumElements()))
      continue;
    bits.push_back({offset, strength > 0, unsigned(std::abs(strength))});
  }
  llvm::sort(bits, [](const ResetBit &a, const ResetBit &b) {
    return a.offset < b.offset;
  });
  return bits;
}

using ResetPlanes = DenseMap<GlobalVariable *, SmallVector<ResetBit>>;

static ResetPlanes collectResetPlanes(Module &module) {
  ResetPlanes planes;
  for (GlobalVariable &global : module.globals()) {
    if (!global.getAttributes().hasAttributes())
      continue;
    auto hints = readResetBits(global);
    if (!hints.empty())
      planes.try_emplace(&global, std::move(hints));
  }
  return planes;
}

/// Follow only integer data dependencies of the identified NBA control bits.
/// These KnownBits describe the normal layout phase, never an LLVM value fact.
static DenseMap<Value *, LayoutBits>
normalClockBits(Function &function, const ResetPlanes &globals) {
  DenseMap<Value *, LayoutBits> values;
  if (globals.empty())
    return values;
  SmallVector<Value *> work;
  const DataLayout &dl = function.getDataLayout();
  auto record = [&](Value *v, KnownBits bits, unsigned weight) {
    if (bits.isUnknown() || bits.hasConflict())
      return;
    auto it = values.find(v);
    if (it != values.end() && it->second.bits == bits &&
        it->second.weight == weight)
      return;
    values.insert_or_assign(v, LayoutBits{std::move(bits), weight});
    work.push_back(v);
  };
  for (Instruction &inst : instructions(function)) {
    auto *load = dyn_cast<LoadInst>(&inst);
    if (!load || !load->getType()->isIntegerTy() ||
        load->getType()->getIntegerBitWidth() > 64)
      continue;
    int64_t bytes = 0;
    Value *base =
        GetPointerBaseWithConstantOffset(load->getPointerOperand(), bytes, dl);
    auto *global = dyn_cast<GlobalVariable>(base);
    if (auto *indirect = dyn_cast<LoadInst>(base)) {
      global = dyn_cast<GlobalVariable>(
          indirect->getPointerOperand()->stripPointerCasts());
      if (!global || !global->getValueType()->isPointerTy())
        continue;
    } else if (!global || global->getValueType()->isPointerTy()) {
      continue;
    }
    if (bytes < 0)
      continue;
    auto it = globals.find(global);
    if (it == globals.end())
      continue;
    const auto &table = it->second;
    unsigned width = load->getType()->getIntegerBitWidth(),
             span = (width + 7) / 8;
    KnownBits bits(width);
    unsigned confidence = 1024;
    auto first = llvm::lower_bound(table, uint64_t(bytes),
                                   [](const ResetBit &bit, uint64_t byte) {
                                     return bit.offset / 8 < byte;
                                   });
    for (; first != table.end(); ++first) {
      uint64_t displacement = first->offset / 8 - uint64_t(bytes);
      if (displacement >= span)
        break;
      unsigned n =
          (dl.isLittleEndian() ? displacement : span - 1 - displacement) * 8 +
          first->offset % 8;
      if (n < width) {
        (first->high ? bits.One : bits.Zero).setBit(n);
        confidence = std::min(confidence, first->weight);
      }
    }
    record(load, std::move(bits), confidence);
  }
  auto operand = [&](Value *v) -> LayoutBits {
    if (auto *c = dyn_cast<ConstantInt>(v))
      return {KnownBits::makeConstant(c->getValue()), 1024};
    auto it = values.find(v);
    if (it != values.end())
      return it->second;
    return {KnownBits(v->getType()->getIntegerBitWidth()), 1024};
  };
  while (!work.empty()) {
    Value *v = work.pop_back_val();
    for (User *user : v->users()) {
      auto *op = dyn_cast<Instruction>(user);
      if (!op || !op->getType()->isIntegerTy() ||
          op->getType()->getIntegerBitWidth() > 64)
        continue;
      unsigned width = op->getType()->getIntegerBitWidth();
      if (isa<TruncInst, SExtInst, ZExtInst>(op)) {
        auto in = operand(v);
        record(op,
               isa<SExtInst>(op) ? in.bits.sext(width)
                                 : in.bits.zextOrTrunc(width),
               in.weight);
        continue;
      }
      if (!isa<BinaryOperator, ICmpInst>(op))
        continue;
      auto lhs = operand(op->getOperand(0)), rhs = operand(op->getOperand(1));
      unsigned weight = std::min(lhs.weight, rhs.weight);
      switch (op->getOpcode()) {
      case Instruction::And:
        record(op, lhs.bits & rhs.bits, weight);
        break;
      case Instruction::Or:
        record(op, lhs.bits | rhs.bits, weight);
        break;
      case Instruction::Xor:
        record(op, lhs.bits ^ rhs.bits, weight);
        break;
      case Instruction::LShr:
        record(op, KnownBits::lshr(lhs.bits, rhs.bits), weight);
        break;
      case Instruction::Shl:
        record(op, KnownBits::shl(lhs.bits, rhs.bits), weight);
        break;
      case Instruction::ICmp: {
        auto *cmp = cast<ICmpInst>(op);
        if (cmp->isEquality())
          if (auto equal = KnownBits::eq(lhs.bits, rhs.bits))
            record(op,
                   KnownBits::makeConstant(APInt(
                       1, *equal == (cmp->getPredicate() == CmpInst::ICMP_EQ))),
                   weight);
        break;
      }
      default:
        break;
      }
    }
  }
  return values;
}

static bool layoutClockedGuards(Function &function, const ResetPlanes &planes) {
  if (function.isDeclaration() ||
      !function.hasFnAttribute(kClockedKernelFnAttr))
    return false;
  DominatorTree dominance(function);
  PostDominatorTree postDominance(function);
  LoopInfo loops(dominance);
  MDBuilder metadata(function.getContext());
  auto *entry = dyn_cast<BranchInst>(function.getEntryBlock().getTerminator());
  Value *sample =
      entry && entry->isConditional() ? entry->getCondition() : nullptr;
  SmallVector<BranchInst *> diamonds;
  unsigned trueBypasses = 0, falseBypasses = 0;
  bool changed = false;
  auto normal = normalClockBits(function, planes);
  SmallVector<std::pair<BranchInst *, LayoutBits>> phaseBranches;
  for (BasicBlock &block : function) {
    auto *branch = dyn_cast<BranchInst>(block.getTerminator());
    if (!branch || !branch->isConditional() ||
        branch->getMetadata(LLVMContext::MD_prof))
      continue;
    BasicBlock *first = branch->getSuccessor(0);
    BasicBlock *second = branch->getSuccessor(1);
    // A loop's back edge is taken on every iteration but the last.
    if (first == second || dominance.dominates(first, &block) ||
        dominance.dominates(second, &block))
      continue;
    // The join is where both paths meet again. When it only returns, the
    // other successor is the rest of the function, not an arm.
    DomTreeNode *node = postDominance.getNode(&block);
    BasicBlock *join =
        node && node->getIDom() ? node->getIDom()->getBlock() : nullptr;
    if (!join || succ_empty(join))
      continue;
    // A join outside the branch's loop makes the branch the loop's exit test:
    // the other successor continues the loop, which is not an arm.
    if (Loop *loop = loops.getLoopFor(&block); loop && !loop->contains(join))
      continue;
    // The same sample often guards many independent register updates. A
    // diamond has no bypass of its own, but the other tests of the sample
    // provide an estimate of which successor should fall through.
    bool sameSample = sample == branch->getCondition() &&
                      !isa<Constant>(sample) && !loops.getLoopFor(&block);
    if (join != first && join != second) {
      auto expected = normal.find(branch->getCondition());
      if (expected != normal.end() && expected->second.bits.isConstant() &&
          !loops.getLoopFor(&block))
        phaseBranches.emplace_back(branch, expected->second);
      if (sameSample)
        diamonds.push_back(branch);
      continue;
    }
    bool trueBypassesArm = join == first;
    branch->setMetadata(LLVMContext::MD_prof, metadata.createBranchWeights(
                                                  trueBypassesArm ? 1000 : 1,
                                                  trueBypassesArm ? 1 : 1000));
    if (sameSample) {
      trueBypasses += trueBypassesArm;
      falseBypasses += !trueBypassesArm;
    }
    changed = true;
  }
  // Require several bypasses with a clear majority before assigning a weight
  // to a two-sided branch. Its actual predicate stays intact.
  unsigned support = std::max(trueBypasses, falseBypasses);
  unsigned dissent = std::min(trueBypasses, falseBypasses);
  if (!diamonds.empty() && support >= 3 && support >= 3 * dissent) {
    bool likelyTrue = trueBypasses > falseBypasses;
    MDNode *weights =
        metadata.createBranchWeights(likelyTrue ? 16 : 1, likelyTrue ? 1 : 16);
    for (BranchInst *branch : diamonds)
      branch->setMetadata(LLVMContext::MD_prof, weights);
    changed = true;
  }
  // A two-sided update has no structural bypass. Use circuit evidence for
  // the unresolved direction, keeping a compatible existing fallthrough.
  // One-sided guards already bypass their conditional update as a unit.
  for (auto &[branch, prediction] : phaseBranches) {
    bool hot = prediction.bits.getConstant().getBoolValue();
    SmallVector<uint32_t, 2> old;
    if (extractBranchWeights(*branch, old) && old.size() == 2 &&
        (hot ? old[0] > old[1] : old[1] > old[0]))
      continue;
    branch->setMetadata(LLVMContext::MD_prof, metadata.createBranchWeights(
                                                  hot ? prediction.weight : 1,
                                                  hot ? 1 : prediction.weight));
    changed = true;
  }
  return changed;
}

} // namespace

bool ClockedGuardLayoutPass::runOnFunction(Function &function) {
  return layoutClockedGuards(function,
                             collectResetPlanes(*function.getParent()));
}

PreservedAnalyses ClockedGuardLayoutPass::run(Module &module,
                                              ModuleAnalysisManager &) {
  bool changed = false;
  auto planes = collectResetPlanes(module);
  for (Function &function : module)
    changed |= layoutClockedGuards(function, planes);
  return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

void registerTalosLLVMPasses(PassBuilder &builder) {
  builder.registerVectorizerStartEPCallback(
      [](FunctionPassManager &passes, OptimizationLevel) {
        passes.addPass(AssembleWideIntegerWordsPass());
        passes.addPass(LimitWideIntegerVectorizationPass());
      });
  builder.registerPipelineParsingCallback(
      [](StringRef name, FunctionPassManager &passes,
         ArrayRef<PassBuilder::PipelineElement>) {
        if (name == "talos-print-instruction-selection") {
          passes.addPass(PrintInstructionSelectionPass());
          return true;
        }
        if (name == "talos-limit-wide-integer-vectorization") {
          passes.addPass(LimitWideIntegerVectorizationPass());
          return true;
        }
        if (name == "talos-assemble-wide-integer-words") {
          passes.addPass(AssembleWideIntegerWordsPass());
          return true;
        }
        if (name == "talos-restore-wide-integer-codegen") {
          passes.addPass(RestoreWideIntegerCodegenPass());
          return true;
        }
        return false;
      });
  builder.registerPipelineParsingCallback(
      [](StringRef name, ModulePassManager &passes,
         ArrayRef<PassBuilder::PipelineElement>) {
        if (name.consume_front("talos-outline-clocked-kernels")) {
          unsigned targetSize = kClockedKernelOutlineTargetSize;
          if (!name.empty() &&
              (!name.consume_front("<") || !name.consume_back(">") ||
               name.getAsInteger(10, targetSize) || targetSize < 4 ||
               targetSize > 65536))
            return false;
          passes.addPass(ClockedKernelOutliningPass(targetSize));
          return true;
        }
        if (name != "talos-clocked-guard-layout")
          return false;
        passes.addPass(ClockedGuardLayoutPass());
        return true;
      });
}

} // namespace talos
