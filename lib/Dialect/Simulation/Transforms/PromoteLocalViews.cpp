//===- PromoteLocalViews.cpp - Promote nonescaping local views --*- C++ -*-===//

#include "talos/Dialect/Simulation/Transforms/PromoteLocalViews.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Transforms/GreedyRewrite.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

#include <algorithm>
#include <optional>

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMPROMOTELOCALVIEWSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"
} // namespace talos

namespace {

using namespace talos::sim;

// IEEE 1800-2023 6.21, 7.4.5, 11.5.1: a nonescaping automatic array can
// use whole-value SSA updates. Preserve declared-range index validity and
// rebuild enclosing selections so aliases and overlapping writes still agree.
struct PromoteLocalArrayView final : OpRewritePattern<SimRefAllocOp> {
  PromoteLocalArrayView(MLIRContext *context, DominanceInfo *dominance)
      : OpRewritePattern<SimRefAllocOp>(context), dominance(dominance) {}

  LogicalResult matchAndRewrite(SimRefAllocOp allocation,
                                PatternRewriter &rewriter) const override {
    Type rootType = allocation.getResult().getType().getElementType();
    // Whole-value promotion is cheap for a word with static selections.
    // Dynamic unpacked elements should retain native element storage: turning
    // an array of small elements into an integer recreates bit packing on
    // every indexed update, even when the complete array fits in a word.
    auto width = getProvenanceSpan(rootType);
    if (!width)
      return failure();
    if (*width <= 64 && getPackedWidth(rootType)) {
      // Let PackedLocalSubelement turn same-domain packed member views into
      // SimRefExtractOp first so PromotePackedLocalView handles them uniformly.
      for (Operation *user : allocation.getResult().getUsers())
        if (auto field = dyn_cast<SimRefSubelementOp>(user))
          if (getPackedMemberOffset(rootType, field.getIndices())) {
            Type parentScalar = getPackedScalarType(rootType);
            Type memberScalar = getPackedScalarType(
                field.getResult().getType().getElementType());
            if (parentScalar && memberScalar &&
                isa<LogicType>(parentScalar) == isa<LogicType>(memberScalar))
              return failure();
          }
    }
    bool hasArrayOrSubView = false;
    for (Operation *user : allocation.getResult().getUsers())
      if (isa<SimRefArrayElementOp, SimRefSubelementOp>(user)) {
        hasArrayOrSubView = true;
        break;
      }
    if (!hasArrayOrSubView)
      return failure();
    bool needsClipping = false;
    bool dynamicUnpackedElement = false;
    SmallVector<Value> pending{allocation.getResult()};
    llvm::SmallDenseSet<Value, 8> visited;
    while (!pending.empty()) {
      Value reference = pending.pop_back_val();
      if (!visited.insert(reference).second)
        continue;
      for (Operation *user : reference.getUsers()) {
        if (user->getParentOp() != allocation->getParentOp())
          return failure();
        if (isa<SimRefArrayElementOp, SimRefSubelementOp, SimRefExtractOp,
                SimRefDynExtractOp>(user)) {
          needsClipping |= isa<SimRefDynExtractOp>(user);
          if (auto element = dyn_cast<SimRefArrayElementOp>(user))
            dynamicUnpackedElement |=
                isa<UnpackedArrayType>(
                    element.getInput().getType().getElementType()) &&
                !matchPattern(element.getIndex(), m_Constant());
          if (auto field = dyn_cast<SimRefSubelementOp>(user)) {
            Type type = field.getInput().getType().getElementType();
            for (int64_t index : field.getIndices()) {
              Type child = getAggregateElementType(type, index);
              // Hard packed union members cover the same bits (IEEE 1800-2023
              // 7.3.1). Other union layouts need their own preservation rules.
              if (isa<UnpackedUnionType>(type))
                return failure();
              if (auto packed = dyn_cast<PackedUnionType>(type);
                  packed && (packed.getIsTagged() ||
                             getPackedWidth(type) != getPackedWidth(child)))
                return failure();
              type = child;
            }
          }
          if (isa<SimRefExtractOp, SimRefDynExtractOp>(user)) {
            Type parent =
                cast<RefType>(user->getOperand(0).getType()).getElementType();
            Type child =
                cast<RefType>(user->getResult(0).getType()).getElementType();
            Type parentScalar = getPackedScalarType(parent);
            Type childScalar = getPackedScalarType(child);
            if (!parentScalar || !childScalar ||
                (!isa<LogicType>(parentScalar) && isa<LogicType>(childScalar)))
              return failure();
          }
          pending.push_back(user->getResult(0));
          continue;
        }
        if (auto load = dyn_cast<SimRefLoadOp>(user);
            load && load.getReference() == reference)
          continue;
        if (auto store = dyn_cast<SimRefStoreOp>(user);
            store && store.getReference() == reference)
          continue;
        return failure();
      }
    }
    if ((*width > 64 || dynamicUnpackedElement) && !needsClipping)
      return failure();
    if (!isPromotableLocalSlot(allocation, dominance))
      return failure();
    SmallVector<Operation *> accesses;
    SmallVector<Operation *> selectedViews;
    // All views must become value selections together: keeping constant views
    // beside whole-array updates prevents alias-safe promotion (IEEE 1800-2023
    // 7.4.5).
    pending.assign(1, allocation.getResult());
    visited.clear();
    while (!pending.empty()) {
      Value reference = pending.pop_back_val();
      if (!visited.insert(reference).second)
        continue;
      for (Operation *user : reference.getUsers())
        if (isa<SimRefArrayElementOp, SimRefSubelementOp, SimRefExtractOp,
                SimRefDynExtractOp>(user)) {
          pending.push_back(user->getResult(0));
          selectedViews.push_back(user);
        } else
          accesses.push_back(user);
    }
    if (accesses.empty())
      return failure();
    for (Operation *access : accesses) {
      Value reference = access->getOperand(isa<SimRefStoreOp>(access) ? 1 : 0);
      SmallVector<Operation *> path;
      while (reference != allocation.getResult()) {
        Operation *view = reference.getDefiningOp();
        path.push_back(view);
        reference = view->getOperand(0);
      }
      if (path.empty())
        continue;
      std::reverse(path.begin(), path.end());
      rewriter.setInsertionPoint(access);
      Value selected = SimRefLoadOp::create(rewriter, access->getLoc(),
                                            rootType, allocation.getResult());
      struct Selection {
        Value parent;
        Value index;
        int64_t ordinal = -1;
        bool unionMember = false;
        Type packedChild{};
      };
      SmallVector<Selection> selections;
      for (Operation *view : path) {
        if (auto array = dyn_cast<SimRefArrayElementOp>(view)) {
          selections.push_back({selected, array.getIndex()});
          selected = SimArrayDynExtractOp::create(
              rewriter, access->getLoc(),
              array.getResult().getType().getElementType(), selected,
              array.getIndex());
        } else if (isa<SimRefExtractOp, SimRefDynExtractOp>(view)) {
          Type parentType = selected.getType();
          Type parentScalar = getPackedScalarType(parentType);
          Type child =
              cast<RefType>(view->getResult(0).getType()).getElementType();
          Type childScalar = getPackedScalarType(child);
          Type planeChild = childScalar;
          if (isa<LogicType>(parentScalar) && isa<IntegerType>(childScalar))
            planeChild =
                LogicType::get(allocation.getContext(), *getPackedWidth(child));
          Value low;
          if (auto fixed = dyn_cast<SimRefExtractOp>(view))
            low = arith::ConstantIntOp::create(rewriter, access->getLoc(),
                                               fixed.getLowBit(), 64);
          else
            low = cast<SimRefDynExtractOp>(view).getLowBit();
          selections.push_back({selected, low, -1, false, child});
          Value bits = selected;
          if (parentType != parentScalar)
            bits = SimPackedFlattenOp::create(rewriter, access->getLoc(),
                                              parentScalar, bits);
          if (isa<LogicType>(parentScalar))
            selected = SimLogicDynExtractOp::create(rewriter, access->getLoc(),
                                                    planeChild, bits, low);
          else
            selected = SimBitsDynExtractOp::create(rewriter, access->getLoc(),
                                                   planeChild, bits, low);
          if (planeChild != childScalar)
            selected = SimLogicToBitsOp::create(rewriter, access->getLoc(),
                                                childScalar, selected);
          if (child != childScalar)
            selected = SimPackedUnflattenOp::create(rewriter, access->getLoc(),
                                                    child, selected);
        } else {
          auto field = cast<SimRefSubelementOp>(view);
          for (int64_t index : field.getIndices()) {
            bool unionMember = isa<PackedUnionType>(selected.getType());
            selections.push_back({selected, {}, index, unionMember});
            selected =
                unionMember
                    ? SimUnionExtractOp::create(
                          rewriter, access->getLoc(),
                          getAggregateElementType(selected.getType(), index),
                          selected, index)
                          .getResult()
                    : SimAggregateExtractOp::create(
                          rewriter, access->getLoc(),
                          getAggregateElementType(selected.getType(), index),
                          selected, index)
                          .getResult();
          }
        }
      }
      if (auto load = dyn_cast<SimRefLoadOp>(access)) {
        rewriter.replaceOp(load, selected);
        continue;
      }
      auto store = cast<SimRefStoreOp>(access);
      selected = store.getValue();
      for (const Selection &selection : llvm::reverse(selections))
        if (selection.packedChild) {
          Type parentType = selection.parent.getType();
          Type parentScalar = getPackedScalarType(parentType);
          Type childScalar = getPackedScalarType(selection.packedChild);
          Value parent = selection.parent;
          if (parentType != parentScalar)
            parent = SimPackedFlattenOp::create(rewriter, store.getLoc(),
                                                parentScalar, parent);
          if (selection.packedChild != childScalar)
            selected = SimPackedFlattenOp::create(rewriter, store.getLoc(),
                                                  childScalar, selected);
          if (isa<LogicType>(parentScalar) && isa<IntegerType>(childScalar))
            selected = SimLogicFromBitsOp::create(
                rewriter, store.getLoc(),
                LogicType::get(allocation.getContext(),
                               *getPackedWidth(selection.packedChild)),
                selected);
          if (isa<LogicType>(parentScalar))
            selected = SimLogicDynInsertOp::create(rewriter, store.getLoc(),
                                                   parentScalar, parent,
                                                   selected, selection.index);
          else
            selected = SimBitsDynInsertOp::create(rewriter, store.getLoc(),
                                                  parentScalar, parent,
                                                  selected, selection.index);
          if (parentType != parentScalar)
            selected = SimPackedUnflattenOp::create(rewriter, store.getLoc(),
                                                    parentType, selected);
        } else if (selection.index)
          selected = SimArrayDynInsertOp::create(
              rewriter, store.getLoc(), selection.parent.getType(),
              selection.parent, selected, selection.index);
        else if (selection.unionMember)
          selected = SimUnionConstructOp::create(rewriter, store.getLoc(),
                                                 selection.parent.getType(),
                                                 selected, selection.ordinal);
        else
          selected = SimAggregateInsertOp::create(
              rewriter, store.getLoc(), selection.parent.getType(),
              selection.parent, selected, selection.ordinal);
      auto replacement = SimRefStoreOp::create(
          rewriter, store.getLoc(), selected, allocation.getResult());
      replacement->setDiscardableAttrs(store->getDiscardableAttrDictionary());
      rewriter.eraseOp(store);
    }
    for (Operation *view : llvm::reverse(selectedViews))
      if (view->use_empty())
        rewriter.eraseOp(view);
    return success();
  }

  DominanceInfo *dominance;
};

// Expose packed-local accesses to ordinary mem2reg. A sliced reference
// otherwise keeps an entire automatic allocation alive even when no reference
// escapes the function (IEEE 1800-2023 6.21). Preserve whole-value dependencies
// for overlapping slices and invalid indices (11.5.1); destructuring them into
// independent slots would be unsound.
struct PromotePackedLocalView final : OpRewritePattern<SimRefAllocOp> {
  PromotePackedLocalView(MLIRContext *context, DominanceInfo *dominance)
      : OpRewritePattern<SimRefAllocOp>(context), dominance(dominance) {}

  LogicalResult matchAndRewrite(SimRefAllocOp allocation,
                                PatternRewriter &rewriter) const override {
    Type rootType = allocation.getResult().getType().getElementType();
    Type rootScalar = getPackedScalarType(rootType);
    auto rootWidth = getPackedWidth(rootType);
    if (!rootScalar || !rootWidth)
      return failure();
    SmallVector<Operation *> directViews;
    for (Operation *user : allocation.getResult().getUsers())
      if (isa<SimRefExtractOp, SimRefDynExtractOp>(user))
        directViews.push_back(user);
    if (directViews.empty())
      return failure();
    // No NBA, event control, ref argument, spawn, return, force or other
    // reference escape may observe these read/modify/write intermediates.
    SmallVector<Value> pending{allocation.getResult()};
    llvm::SmallDenseSet<Value, 8> visited;
    while (!pending.empty()) {
      Value reference = pending.pop_back_val();
      if (!visited.insert(reference).second)
        continue;
      for (Operation *user : reference.getUsers()) {
        if (user->getParentOp() != allocation->getParentOp())
          return failure();
        if (isa<SimRefExtractOp, SimRefDynExtractOp>(user)) {
          pending.push_back(user->getResult(0));
          continue;
        }
        if (auto load = dyn_cast<SimRefLoadOp>(user)) {
          if (load.getReference() == reference)
            continue;
        }
        if (auto store = dyn_cast<SimRefStoreOp>(user)) {
          if (store.getReference() == reference)
            continue;
        }
        return failure();
      }
    }
    SmallVector<Operation *> eligible;
    for (Operation *view : directViews) {
      Type partType =
          cast<RefType>(view->getResult(0).getType()).getElementType();
      Type partScalar = getPackedScalarType(partType);
      auto partWidth = getPackedWidth(partType);
      if (!partScalar || !partWidth)
        continue;
      if (!(isa<LogicType>(rootScalar) && isa<IntegerType>(partScalar)) &&
          isa<LogicType>(rootScalar) != isa<LogicType>(partScalar))
        continue;
      if (auto fixed = dyn_cast<SimRefExtractOp>(view))
        if (fixed.getLowBit() > *rootWidth ||
            *partWidth > *rootWidth - fixed.getLowBit())
          continue;
      if (!llvm::all_of(view->getResult(0).getUsers(), [](Operation *user) {
            return isa<SimRefLoadOp, SimRefStoreOp>(user);
          }))
        continue; // Nested views are flattened by canonicalization first.
      eligible.push_back(view);
    }
    if (eligible.empty() || !isPromotableLocalSlot(allocation, dominance))
      return failure();
    for (Operation *view : eligible) {
      Type partType =
          cast<RefType>(view->getResult(0).getType()).getElementType();
      Type partScalar = getPackedScalarType(partType);
      auto partWidth = getPackedWidth(partType);
      Type planePartScalar = partScalar;
      if (isa<LogicType>(rootScalar) && isa<IntegerType>(partScalar))
        planePartScalar = LogicType::get(allocation.getContext(), *partWidth);
      auto fixed = dyn_cast<SimRefExtractOp>(view);
      auto dynamic = dyn_cast<SimRefDynExtractOp>(view);
      SmallVector<Operation *> users(view->getResult(0).getUsers());
      for (Operation *user : users) {
        rewriter.setInsertionPoint(user);
        Value current = SimRefLoadOp::create(rewriter, user->getLoc(), rootType,
                                             allocation.getResult());
        if (rootType != rootScalar)
          current = SimPackedFlattenOp::create(rewriter, user->getLoc(),
                                               rootScalar, current);
        if (auto load = dyn_cast<SimRefLoadOp>(user)) {
          Value part;
          if (fixed) {
            // Fixed two-state views are canonicalized with bits.dyn_extract,
            // whose normalized constant index folds to the equivalent slice.
            if (isa<IntegerType>(rootScalar)) {
              Value low = arith::ConstantIntOp::create(rewriter, load.getLoc(),
                                                       fixed.getLowBit(), 64);
              part = SimBitsDynExtractOp::create(rewriter, load.getLoc(),
                                                 planePartScalar, current, low);
            } else
              part = SimLogicExtractOp::create(rewriter, load.getLoc(),
                                               planePartScalar, current,
                                               fixed.getLowBitAttr());
          } else {
            if (isa<IntegerType>(rootScalar))
              part = SimBitsDynExtractOp::create(rewriter, load.getLoc(),
                                                 planePartScalar, current,
                                                 dynamic.getLowBit());
            else
              part = SimLogicDynExtractOp::create(rewriter, load.getLoc(),
                                                  planePartScalar, current,
                                                  dynamic.getLowBit());
          }
          // IEEE 1800-2023 6.11.2, 7.3.1: a mixed packed union stores
          // four-state bits. Reading a two-state member converts X/Z to zero;
          // writing that member inserts known bits while preserving other bits.
          if (planePartScalar != partScalar)
            part = SimLogicToBitsOp::create(rewriter, load.getLoc(), partScalar,
                                            part);
          if (partType != partScalar)
            part = SimPackedUnflattenOp::create(rewriter, load.getLoc(),
                                                partType, part);
          rewriter.replaceOp(load, part);
        } else {
          auto store = cast<SimRefStoreOp>(user);
          Value part = store.getValue();
          if (partType != partScalar)
            part = SimPackedFlattenOp::create(rewriter, store.getLoc(),
                                              partScalar, part);
          if (planePartScalar != partScalar)
            part = SimLogicFromBitsOp::create(rewriter, store.getLoc(),
                                              planePartScalar, part);
          Value merged;
          Value low;
          if (fixed) {
            if (isa<LogicType>(rootScalar))
              merged = SimLogicInsertOp::create(rewriter, store.getLoc(),
                                                rootScalar, current, part,
                                                fixed.getLowBitAttr());
            else
              low = arith::ConstantIntOp::create(rewriter, store.getLoc(),
                                                 fixed.getLowBit(), 64);
          } else
            low = dynamic.getLowBit();
          if (!merged) {
            if (isa<IntegerType>(rootScalar))
              merged = SimBitsDynInsertOp::create(
                  rewriter, store.getLoc(), rootScalar, current, part, low);
            else
              merged = SimLogicDynInsertOp::create(
                  rewriter, store.getLoc(), rootScalar, current, part, low);
          }
          if (rootType != rootScalar)
            merged = SimPackedUnflattenOp::create(rewriter, store.getLoc(),
                                                  rootType, merged);
          auto replacement = SimRefStoreOp::create(
              rewriter, store.getLoc(), merged, allocation.getResult());
          replacement->setDiscardableAttrs(
              store->getDiscardableAttrDictionary());
          rewriter.eraseOp(store);
        }
      }
      rewriter.eraseOp(view);
    }
    return success();
  }

  DominanceInfo *dominance;
};

struct LocalViewScan {
  bool hasAlloc = false;
  bool hasControlBoundary = false;
};

static LocalViewScan scanLocalViews(SimFuncOp function) {
  LocalViewScan result;
  for (Block &block : function.getBody()) {
    if (!result.hasControlBoundary &&
        isa<SimControlBoundaryOp>(block.getTerminator()))
      result.hasControlBoundary = true;
    if (!result.hasAlloc) {
      for (Operation &op : block) {
        if (isa<SimRefAllocOp>(op)) {
          result.hasAlloc = true;
          break;
        }
      }
    }
    if (result.hasAlloc && result.hasControlBoundary)
      break;
  }
  return result;
}

static bool runPromoteLocalViews(SimFuncOp function, DominanceInfo *dominance) {
  RewritePatternSet patterns(function.getContext());
  patterns.add<PromoteLocalArrayView, PromotePackedLocalView>(
      function.getContext(), dominance);
  GreedyRewriteConfig config;
  config.setRegionSimplificationLevel(GreedySimplifyRegionLevel::Disabled);
  bool changed = false;
  (void)talos::applyReachablePatternsGreedily(
      function.getBody(), std::move(patterns), config, &changed);
  return changed;
}

struct TalosSimPromoteLocalViewsPass final
    : talos::impl::TalosSimPromoteLocalViewsPassBase<
          TalosSimPromoteLocalViewsPass> {
  void runOnOperation() override {
    SimFuncOp function = getOperation();
    if (function.isExternal()) {
      markAllAnalysesPreserved();
      return;
    }
    LocalViewScan scan = scanLocalViews(function);
    if (!scan.hasAlloc) {
      markAllAnalysesPreserved();
      return;
    }
    DominanceInfo *dominance =
        scan.hasControlBoundary ? &getAnalysis<DominanceInfo>() : nullptr;
    if (!runPromoteLocalViews(function, dominance))
      markAllAnalysesPreserved();
  }
};

} // namespace

bool talos::promoteLocalViews(sim::SimFuncOp function,
                              DominanceInfo *dominance) {
  if (function.isExternal())
    return false;
  LocalViewScan scan = scanLocalViews(function);
  if (!scan.hasAlloc)
    return false;
  std::optional<DominanceInfo> ownedDominance;
  if (scan.hasControlBoundary && !dominance) {
    ownedDominance.emplace(function);
    dominance = &*ownedDominance;
  }
  return runPromoteLocalViews(function, dominance);
}
