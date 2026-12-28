//===- SimulationAOTMaterializationTables.cpp - Schedule state, tables ----===//
//
// The schedule state and promotion globals, the promotion readiness functions,
// the node, NBA site and fanout tables, the ingress globals, the root slot
// tables and the static schedule tables.
//
//===----------------------------------------------------------------------===//

#include "NativeEvalPlanBuilder.h"

#include "NativeRuntimeCalls.h"
#include "SimulationAOTPlanning.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationEvalReadySet.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include <map>

using namespace mlir;

namespace talos::detail {

// A two-state bank has no X/Z words: its slot passes no unknown array, which
// the runtime accepts only in a two-state executable and reads as zero.
static std::string makeWholeNBASlot(ModuleOp module, Location loc,
                                    Type slotType, StringRef bank,
                                    uint64_t width, bool twoState) {
  Type storage = LLVM::LLVMArrayType::get(slotType, 1);
  std::string name = (Twine(bank) + ".slot").str();
  makeConstantGlobal(
      module, loc, storage, name, LLVM::Linkage::Internal, 8,
      [&](OpBuilder &init) {
        Value entry = LLVM::ZeroOp::create(init, loc, slotType);
        unsigned index = 0;
        for (StringRef field :
             {"offset", "value", "unknown", "valid", "transient"})
          entry = insertValue(
              init, loc, entry,
              twoState && field == "unknown"
                  ? LLVM::ZeroOp::create(
                        init, loc, LLVM::LLVMPointerType::get(init.getContext()))
                        .getResult()
                  : wholeNBAField(init, loc, bank, field),
              index++);
        entry =
            insertValue(init, loc, entry,
                        llvmConstant(init, loc, init.getI64Type(),
                                     TALOS_RT_NBA_SLOT_WHOLE_CHANGE | width),
                        index);
        return Value(LLVM::InsertValueOp::create(
            init, loc, LLVM::ZeroOp::create(init, loc, storage), entry,
            ArrayRef<int64_t>{0}));
      });
  return name;
}

void NativeEvalPlanBuilder::emitScheduleStateGlobals() {
  Type stateType = LLVM::LLVMArrayType::get(pointer, actorCount);
  evalFastNBARootsName =
      schedule::getEvalMaskGlobalName(schedule::EvalMask::FastNBARoots);
  constexpr StringLiteral promotionLatchedName =
      "__talos_eval_promotion_latched_v1";
  constexpr StringLiteral promotionKernelLatchedName =
      "__talos_eval_kernel_promotion_latched_v1";
  const StringRef promotionPendingMaskName =
      schedule::getEvalMaskGlobalName(schedule::EvalMask::PromotionPending);
  ownerCount = std::max<size_t>(64, mergedFragments.size());
  allOwners = APInt::getAllOnes(ownerCount);
  readyLayout = EvalReadySetLayout(ownerCount);
  pathGuardedOwnerMask = APInt(ownerCount, 0);

  builder.setInsertionPointToStart(module.getBody());
  auto state = LLVM::GlobalOp::create(builder, location, stateType, false,
                                      LLVM::Linkage::Internal, stateName,
                                      Attribute{}, 8);
  Block *initializer = new Block;
  state.getInitializerRegion().push_back(initializer);
  builder.setInsertionPointToStart(initializer);
  LLVM::ReturnOp::create(builder, location,
                         LLVM::ZeroOp::create(builder, location, stateType));

  builder.setInsertionPointToStart(module.getBody());
  auto periodicTermination = LLVM::GlobalOp::create(
      builder, location, pointer, false, LLVM::Linkage::Internal,
      periodicTerminationName, Attribute{}, 8);
  Block *periodicTerminationInitializer = new Block;
  periodicTermination.getInitializerRegion().push_back(
      periodicTerminationInitializer);
  builder.setInsertionPointToStart(periodicTerminationInitializer);
  LLVM::ReturnOp::create(builder, location,
                         LLVM::ZeroOp::create(builder, location, pointer));

  builder.setInsertionPointToStart(module.getBody());
  auto terminationContext = LLVM::GlobalOp::create(
      builder, location, pointer, false, LLVM::Linkage::Internal,
      terminationContextName, Attribute{}, 8);
  Block *terminationContextInitializer = new Block;
  terminationContext.getInitializerRegion().push_back(
      terminationContextInitializer);
  builder.setInsertionPointToStart(terminationContextInitializer);
  LLVM::ReturnOp::create(builder, location,
                         LLVM::ZeroOp::create(builder, location, pointer));

  // Packed NBA staging may already have created the step evidence globals.
  materializeEvalStepFourStateGlobals(module, nbaTaintWordCount);
  if (nbaTaintWordCount != 0) {
    Type taintType = LLVM::LLVMArrayType::get(i64, nbaTaintWordCount);
    builder.setInsertionPointToStart(module.getBody());
    auto fastRoots = LLVM::GlobalOp::create(
        builder, location, taintType, false, LLVM::Linkage::Internal,
        evalFastNBARootsName, Attribute{}, 8);
    Block *fastRootsInitializer = new Block;
    fastRoots.getInitializerRegion().push_back(fastRootsInitializer);
    builder.setInsertionPointToStart(fastRootsInitializer);
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, taintType));
  }
  builder.setInsertionPointToStart(module.getBody());
  promotionLatched = LLVM::GlobalOp::create(
      builder, location, builder.getI8Type(), false, LLVM::Linkage::Internal,
      promotionLatchedName, builder.getI8IntegerAttr(0), 1);

  Type kernelLatchType =
      LLVM::LLVMArrayType::get(builder.getI8Type(), mergedFragments.size());
  builder.setInsertionPointToStart(module.getBody());
  promotionKernelLatched = LLVM::GlobalOp::create(
      builder, location, kernelLatchType, false, LLVM::Linkage::Internal,
      promotionKernelLatchedName, Attribute{}, 1);
  Block *kernelLatchInitializer = new Block;
  promotionKernelLatched.getInitializerRegion().push_back(
      kernelLatchInitializer);
  builder.setInsertionPointToStart(kernelLatchInitializer);
  LLVM::ReturnOp::create(
      builder, location,
      LLVM::ZeroOp::create(builder, location, kernelLatchType));

  initialPromotionPendingMask = APInt(ownerCount, 0);
  alwaysKnownOwners.resize(mergedFragments.size());
  for (auto [index, executor] : llvm::enumerate(mergedTwoStateExecutors)) {
    if (executor.empty())
      continue;
    // A proof without a range has nothing to wait for.
    if (mergedPromotionRanges[index].empty())
      alwaysKnownOwners.set(index);
    else
      initialPromotionPendingMask.setBit(mergedFragments[index].bit);
  }
  builder.setInsertionPointToStart(module.getBody());
  Type pendingMaskType =
      LLVM::LLVMArrayType::get(i64, initialPromotionPendingMask.getNumWords());
  auto promotionPendingMask = LLVM::GlobalOp::create(
      builder, location, pendingMaskType, false, LLVM::Linkage::Internal,
      promotionPendingMaskName, Attribute{}, 8);
  Block *pendingInitializer = new Block;
  promotionPendingMask.getInitializerRegion().push_back(pendingInitializer);
  builder.setInsertionPointToStart(pendingInitializer);
  Value pendingInitial =
      LLVM::ZeroOp::create(builder, location, pendingMaskType);
  for (unsigned word = 0; word != initialPromotionPendingMask.getNumWords();
       ++word)
    pendingInitial = LLVM::InsertValueOp::create(
        builder, location, pendingInitial,
        llvmConstant(builder, location, i64,
                     ownerMaskWord(initialPromotionPendingMask, word)),
        ArrayRef<int64_t>{word});
  LLVM::ReturnOp::create(builder, location, pendingInitial);

  // Preserve the revision-verified physical proof ranges for the final LLVM
  // reverse index. These describe value-domain certificates, not new owners.
  SmallVector<Attribute> promotionDependencies;
  for (auto [index, executor] : llvm::enumerate(mergedTwoStateExecutors)) {
    if (executor.empty() || mergedPromotionRanges[index].empty())
      continue;
    SmallVector<int64_t> encoded;
    for (const auto &range : mergedPromotionRanges[index]) {
      encoded.push_back(range.bitOffset);
      encoded.push_back(range.bitWidth);
    }
    promotionDependencies.push_back(schedule::KernelProofDependencyAttr::get(
        builder.getContext(), builder.getI64IntegerAttr(index),
        builder.getI64IntegerAttr(mergedFragments[index].bit),
        builder.getDenseI64ArrayAttr(encoded)));
  }
  ::talos::schedule::set<::talos::schedule::Field::EvalKernelProofDependencies>(
      promotionKernelLatched, builder.getArrayAttr(promotionDependencies));
}

// Declare in the original symbol order, but build the reset body only
// once the immutable ranked chunk plan has sized its independent domains.
// Context installation and external intervention must clear every positive
// group proof even if no member certificate matched (LRM 4.6, 38.34).
void NativeEvalPlanBuilder::emitPromotionReset(uint64_t groupCount) {
  Block *invalidateEntry = promotionInvalidate.addEntryBlock(builder);
  builder.setInsertionPointToStart(invalidateEntry);
  // Zero `bytes` bytes at global `name`.
  auto clearBytes = [&](StringRef name, uint64_t bytes) {
    Value address = LLVM::AddressOfOp::create(builder, location, pointer, name);
    Value zero = llvmConstant(builder, location, builder.getI8Type(), 0);
    LLVM::MemsetOp::create(builder, location, address, zero,
                           llvmConstant(builder, location, i64, bytes),
                           /*isVolatile=*/false);
  };
  Value notLatched = llvmConstant(builder, location, builder.getI8Type(), 0);
  LLVM::StoreOp::create(
      builder, location, notLatched,
      LLVM::AddressOfOp::create(builder, location, pointer,
                                promotionLatched.getSymName()),
      1);
  clearBytes(promotionKernelLatched.getSymName(), mergedFragments.size());
  if (groupCount)
    clearBytes(groupPromotionLatchName, groupCount);
  storeMaskWords(builder, location, schedule::EvalMask::PromotionPending,
                 initialPromotionPendingMask);
  if (nbaTaintWordCount != 0)
    clearBytes(evalFastNBARootsName,
               uint64_t{nbaTaintWordCount} * sizeof(uint64_t));
  LLVM::ReturnOp::create(builder, location, ValueRange{});
}

LogicalResult NativeEvalPlanBuilder::emitPromotionReadinessFunctions() {
  if (failed(materializeNativeKernelPromotionReadiness(
          module, stateLayout.bitCount, mergedPromotionRanges,
          mergedTwoStateExecutors, mergedFragments, resolved->rankedNodes)))
    return failure();

  // Path-dependent entry bodies keep activation-local probes. They do not
  // participate in a model-wide controller promotion certificate.
  for (auto [index, name] : llvm::enumerate(mergedTwoStateExecutors))
    if (auto function = executorSymbols->lookup<LLVM::LLVMFuncOp>(name))
      if (::talos::schedule::has<schedule::metadata::evalPathGuardedTwoState>(
              function))
        pathGuardedOwnerMask.setBit(mergedFragments[index].bit);

  builder.setInsertionPointToEnd(module.getBody());
  auto promotionReady = LLVM::LLVMFuncOp::create(
      builder, location, promotionReadyName,
      LLVM::LLVMFunctionType::get(builder.getI1Type(), {}, false));
  promotionReady->setAttr(
      "passthrough",
      builder.getArrayAttr({builder.getStringAttr("alwaysinline")}));
  Block *entry = promotionReady.addEntryBlock(builder);
  Block *scan = new Block;
  Block *alreadyKnown = new Block;
  promotionReady.getBody().push_back(scan);
  promotionReady.getBody().push_back(alreadyKnown);
  builder.setInsertionPointToStart(entry);
  Value latchedAddress = LLVM::AddressOfOp::create(
      builder, location, pointer, promotionLatched.getSymName());
  Value latched = LLVM::LoadOp::create(builder, location, builder.getI8Type(),
                                       latchedAddress, 1);
  Value isLatched = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, latched,
      llvmConstant(builder, location, builder.getI8Type(), 0));
  cf::CondBranchOp::create(builder, location, isLatched, alreadyKnown,
                           ValueRange{}, scan, ValueRange{});

  builder.setInsertionPointToStart(alreadyKnown);
  LLVM::ReturnOp::create(
      builder, location,
      llvmConstant(builder, location, builder.getI1Type(), 1));

  builder.setInsertionPointToStart(scan);
  Value pending = maskedMaskWords(
      builder, location, schedule::EvalMask::PromotionPending, allOwners);
  Value known =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                            pending, llvmConstant(builder, location, i64, 0));
  LLVM::StoreOp::create(
      builder, location,
      arith::SelectOp::create(
          builder, location, known,
          llvmConstant(builder, location, builder.getI8Type(), 1), latched),
      latchedAddress, 1);
  LLVM::ReturnOp::create(builder, location, known);

  // Runtime intervention invalidates the selected two-state closure without
  // scanning it. The next quiescent generated dispatch performs the single
  // masked unknown-plane scan and selects the appropriate variant again.
  builder.setInsertionPointToEnd(module.getBody());
  promotionInvalidate = LLVM::LLVMFuncOp::create(
      builder, location, promotionInvalidateName,
      LLVM::LLVMFunctionType::get(LLVM::LLVMVoidType::get(context), {}, false));
  promotionInvalidate->setAttr(
      "passthrough", builder.getArrayAttr({builder.getStringAttr("noinline"),
                                           builder.getStringAttr("cold")}));

  // The runtime calls this only while its transient fine scheduler is
  // quiescent. Keep the internal i1 promotion predicate convenient for the
  // generated coordinator and expose an ABI-sized result in the plan.
  builder.setInsertionPointToEnd(module.getBody());
  auto promotionQuery =
      LLVM::LLVMFuncOp::create(builder, location, promotionQueryName,
                               LLVM::LLVMFunctionType::get(i32, {}, false));
  Block *queryEntry = promotionQuery.addEntryBlock(builder);
  builder.setInsertionPointToStart(queryEntry);
  Value queryReady =
      LLVM::CallOp::create(builder, location, TypeRange{builder.getI1Type()},
                           SymbolRefAttr::get(context, promotionReadyName),
                           ValueRange{})
          .getResult();
  LLVM::ReturnOp::create(
      builder, location,
      arith::ExtUIOp::create(builder, location, i32, queryReady));
  return success();
}

uint32_t
NativeEvalPlanBuilder::ingressWordCount(const NativeEvalClockKernel &kernel) {
  (void)kernel;
  size_t bits = mergedFragments.size();
  return static_cast<uint32_t>((bits + 63) / 64);
}

LogicalResult NativeEvalPlanBuilder::emitNodeTablesAndIngressGlobals() {
  Type nodeType = LLVM::LLVMStructType::getLiteral(context, {i32, i32, i32});
  Type nodesType = LLVM::LLVMArrayType::get(nodeType, executableNodes.size());
  SmallVector<Attribute> nodeRows;
  nodeRows.reserve(executableNodes.size());
  for (const auto &node : executableNodes)
    nodeRows.push_back(integerStructAttr(
        cast<LLVM::LLVMStructType>(nodeType),
        {node.actor_slot, node.continuation, node.fusion_group}));
  makeConstantGlobal(module, location, nodesType, nodesName,
                     LLVM::Linkage::Internal, 4,
                     ArrayAttr::get(context, nodeRows));

  nbaDirtyWordCount = static_cast<uint32_t>((nbaRoots.size() + 63) / 64);
  nbaDirtySummaryWordCount = (nbaDirtyWordCount + 63) / 64;
  if (nbaDirtyWordCount != 0) {
    Type dirtyType = LLVM::LLVMArrayType::get(i64, nbaDirtyWordCount);
    if (auto declaration =
            module.lookupSymbol<LLVM::GlobalOp>(nbaDirtyRootsName)) {
      if (!declaration.getInitializerRegion().empty() ||
          declaration.getValue() || declaration.getGlobalType() != dirtyType)
        return declaration.emitError(
                   "incompatible native NBA state declaration"),
               failure();
      declaration.erase();
    }
    builder.setInsertionPointToStart(module.getBody());
    auto dirty = LLVM::GlobalOp::create(builder, location, dirtyType, false,
                                        LLVM::Linkage::Internal,
                                        nbaDirtyRootsName, Attribute{}, 8);
    Block *dirtyInitializer = new Block;
    dirty.getInitializerRegion().push_back(dirtyInitializer);
    builder.setInsertionPointToStart(dirtyInitializer);
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, dirtyType));
  }
  if (nbaDirtySummaryWordCount != 0) {
    Type summaryType = LLVM::LLVMArrayType::get(i64, nbaDirtySummaryWordCount);
    if (auto declaration =
            module.lookupSymbol<LLVM::GlobalOp>(nbaDirtySummaryName)) {
      if (!declaration.getInitializerRegion().empty() ||
          declaration.getValue() || declaration.getGlobalType() != summaryType)
        return declaration.emitError(
                   "incompatible native NBA state declaration"),
               failure();
      declaration.erase();
    }
    builder.setInsertionPointToStart(module.getBody());
    auto summary = LLVM::GlobalOp::create(builder, location, summaryType, false,
                                          LLVM::Linkage::Internal,
                                          nbaDirtySummaryName, Attribute{}, 8);
    Block *summaryInitializer = new Block;
    summary.getInitializerRegion().push_back(summaryInitializer);
    builder.setInsertionPointToStart(summaryInitializer);
    LLVM::ReturnOp::create(
        builder, location,
        LLVM::ZeroOp::create(builder, location, summaryType));
  }
  Type nbaSiteType = LLVM::LLVMStructType::getLiteral(context, {i64, i32, i32});
  if (!nbaSites.empty()) {
    Type sitesType = LLVM::LLVMArrayType::get(nbaSiteType, nbaSites.size());
    SmallVector<Attribute> rows;
    rows.reserve(nbaSites.size());
    for (const auto &site : nbaSites)
      rows.push_back(integerStructAttr(cast<LLVM::LLVMStructType>(nbaSiteType),
                                       {site.site, site.root, site.storage}));
    makeConstantGlobal(module, location, sitesType, nbaSitesName,
                       LLVM::Linkage::Internal, 8,
                       ArrayAttr::get(context, rows));
  }
  Type fanoutType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i32, i32, i32, i32, i64, i64, i32, i32});
  if (!fanoutEntries.empty()) {
    Type entriesType =
        LLVM::LLVMArrayType::get(fanoutType, fanoutEntries.size());
    SmallVector<Attribute> rows;
    rows.reserve(fanoutEntries.size());
    for (const auto &entry : fanoutEntries)
      rows.push_back(integerStructAttr(
          cast<LLVM::LLVMStructType>(fanoutType),
          {entry.static_state, entry.actor_slot, entry.continuation, entry.edge,
           entry.compute_node, entry.reserved, entry.low_bit, entry.bit_width,
           entry.kernel, entry.merged_bit}));
    makeConstantGlobal(module, location, entriesType, fanoutName,
                       LLVM::Linkage::Internal, 8,
                       ArrayAttr::get(context, rows));
  }
  if (!staticFanoutPlan.watchedRanges.empty()) {
    auto rangeType =
        LLVM::LLVMStructType::getLiteral(context, {i32, i32, i64, i64});
    SmallVector<Attribute> rows;
    for (const auto &range : staticFanoutPlan.watchedRanges)
      rows.push_back(
          integerStructAttr(rangeType, {range.static_state, range.edge,
                                        range.low_bit, range.bit_width}));
    Type rangesType = LLVM::LLVMArrayType::get(rangeType, rows.size());
    makeConstantGlobal(module, location, rangesType, watchedRangesName,
                       LLVM::Linkage::Internal, 8,
                       ArrayAttr::get(context, rows));
  }
  builder.setInsertionPointToStart(module.getBody());
  if (!clockKernels.empty()) {
    Type ingressType = LLVM::LLVMArrayType::get(i64, readyLayout.storageWords);
    auto ingress = LLVM::GlobalOp::create(builder, location, ingressType, false,
                                          LLVM::Linkage::Internal,
                                          evalModelIngressName, Attribute{}, 8);
    Block *initializer = new Block;
    ingress.getInitializerRegion().push_back(initializer);
    OpBuilder initializerBuilder = OpBuilder::atBlockBegin(initializer);
    LLVM::ReturnOp::create(
        initializerBuilder, location,
        LLVM::ZeroOp::create(initializerBuilder, location, ingressType));
  }
  for (const NativeEvalClockKernel &kernel : clockKernels) {
    uint32_t words = ingressWordCount(kernel);
    Type activeType = LLVM::LLVMArrayType::get(i64, words);
    auto active = LLVM::GlobalOp::create(builder, location, activeType, false,
                                         LLVM::Linkage::Internal,
                                         kernel.activeName, Attribute{}, 8);
    Block *activeInitializer = new Block;
    active.getInitializerRegion().push_back(activeInitializer);
    OpBuilder activeBuilder = OpBuilder::atBlockBegin(activeInitializer);
    LLVM::ReturnOp::create(
        activeBuilder, location,
        LLVM::ZeroOp::create(activeBuilder, location, activeType));
  }
  return success();
}

LogicalResult NativeEvalPlanBuilder::emitRootSlotTables() {
  rootSlots = SmallVector<SmallVector<const DynamicEvalNBA *>>(nbaRoots.size());
  // Every runtime site on a generated ordered root uses this same record
  // decoder, so initializer/cold writes retain their exact captured payload
  // and relative order with hot writes (LRM 4.6(b), 10.4.2).
  if (hasOrderedNBA &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    for (const auto &site : staticNBAPlan.sites) {
      if (!orderedNBARoots.contains(site.root))
        continue;
      auto width = staticNBAPlan.siteWidths.find(site.site);
      // The graph may retain IDs for eliminated clones. No enqueue remains
      // to capture a payload for those sites (LRM 10.4.2).
      if (width == staticNBAPlan.siteWidths.end())
        continue;
      uint64_t chunks = (width->second + 63) / 64;
      for (uint64_t index = 0; index != chunks; ++index) {
        uint64_t recordSite =
            chunks == 1 ? site.site : evalNBAChunkSite(site.site, index);
        if (!dynamicNBAIndices.try_emplace(recordSite, dynamicEvalNBAs.size())
                 .second)
          continue;
        DynamicEvalNBA entry{
            site.root, recordSite,
            std::min<uint64_t>(64, width->second - index * 64)};
        entry.queued = true;
        entry.atomicWidth = atomicOrderedWidth(site.root, width->second);
        entry.offsetName = "offset";
        entry.valueName = "value";
        entry.unknownName = "unknown";
        dynamicEvalNBAs.push_back(std::move(entry));
      }
    }
  }
  rootSlotNames = SmallVector<std::string>(nbaRoots.size());
  if (::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    for (const DynamicEvalNBA &entry : dynamicEvalNBAs)
      if (!entry.queued)
        rootSlots[entry.rootIndex].push_back(&entry);
    Type slotType = LLVM::LLVMStructType::getLiteral(
        context, {pointer, pointer, pointer, pointer, pointer, i64});
    for (auto [root, entries] : llvm::enumerate(rootSlots)) {
      if (!changeBanks[root].empty()) {
        if (!entries.empty())
          return module.emitError(
              "whole-value NBA bank overlaps a fixed capture slot");
        rootSlotNames[root] =
            makeWholeNBASlot(module, location, slotType, changeBanks[root],
                             nbaRoots[root].bit_width, twoStateBanks);
        continue;
      }
      if (entries.empty())
        continue;
      rootSlotNames[root] =
          (Twine("__talos_eval_nba_slots_") + Twine(root)).str();
      Type slotsType = LLVM::LLVMArrayType::get(slotType, entries.size());
      makeConstantGlobal(
          module, location, slotsType, rootSlotNames[root],
          LLVM::Linkage::Internal, 8, [&, &entries = entries](OpBuilder &init) {
            Value slots = LLVM::ZeroOp::create(init, location, slotsType);
            for (auto [index, entry] : llvm::enumerate(entries)) {
              Value slot = LLVM::ZeroOp::create(init, location, slotType);
              SmallVector<StringRef> names{entry->offsetName, entry->valueName,
                                           entry->unknownName,
                                           entry->validName};
              for (auto [field, name] : llvm::enumerate(names))
                slot = insertValue(
                    init, location, slot,
                    LLVM::AddressOfOp::create(init, location, pointer, name),
                    field);
              slot = insertValue(
                  init, location, slot,
                  LLVM::AddressOfOp::create(init, location, pointer,
                                            entry->validName + ".transition"),
                  4);
              slot = insertValue(
                  init, location, slot,
                  llvmConstant(init, location, i64, entry->width), 5);
              slots = LLVM::InsertValueOp::create(
                  init, location, slots, slot,
                  ArrayRef<int64_t>{static_cast<int64_t>(index)});
            }
            return slots;
          });
    }
  }
  if (sharedCalendar && !nbaRoots.empty()) {
    // All native bodies, including callees and cold copies, have staged
    // their captures here. Only the committers built next take accumulator
    // addresses for other reasons. A bytecode-only writer also has storage
    // allocated, but only the runtime can own its dirty bit (4.6(b), 10.4.2).
    llvm::DenseSet<StringRef> captures;
    module.walk([&](schedule::NativeNBAAccumulatorAddressOp address) {
      captures.insert(address.getGlobal());
    });
    for (auto [root, name] :
         llvm::enumerate(staticNBAPlan.generatedAccumulators))
      generatedNBARoots.push_back(captures.contains(name) ||
                                  !rootSlotNames[root].empty() ||
                                  orderedNBARoots.contains(root));
  }
  return success();
}

void NativeEvalPlanBuilder::emitStaticScheduleTables() {
  Type nbaRootType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i64, pointer, pointer, i64});
  if (!nbaRoots.empty()) {
    Type rootsType = LLVM::LLVMArrayType::get(nbaRootType, nbaRoots.size());
    makeConstantGlobal(
        module, location, rootsType, nbaRootsName, LLVM::Linkage::Internal, 8,
        [&](OpBuilder &initializerBuilder) {
          Value roots =
              LLVM::ZeroOp::create(initializerBuilder, location, rootsType);
          for (auto [index, root] : llvm::enumerate(nbaRoots)) {
            Value value =
                LLVM::ZeroOp::create(initializerBuilder, location, nbaRootType);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i32,
                                             root.commit_node),
                                0);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i32,
                                             root.static_state),
                                1);
            value = insertValue(
                initializerBuilder, location, value,
                llvmConstant(initializerBuilder, location, i64, root.bit_width),
                2);
            Value accumulator =
                (!sharedCalendar || generatedNBARoots[index]) &&
                        index < staticNBAPlan.generatedAccumulators.size() &&
                        !staticNBAPlan.generatedAccumulators[index].empty()
                    ? LLVM::AddressOfOp::create(
                          initializerBuilder, location, pointer,
                          staticNBAPlan.generatedAccumulators[index])
                          .getResult()
                    : LLVM::ZeroOp::create(initializerBuilder, location,
                                           pointer)
                          .getResult();
            value = insertValue(initializerBuilder, location, value,
                                accumulator, 3);
            Value slots =
                rootSlotNames[index].empty()
                    ? LLVM::ZeroOp::create(initializerBuilder, location,
                                           pointer)
                          .getResult()
                    : LLVM::AddressOfOp::create(initializerBuilder, location,
                                                pointer, rootSlotNames[index])
                          .getResult();
            value = insertValue(initializerBuilder, location, value, slots, 4);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i64,
                                             changeBanks[index].empty()
                                                 ? rootSlots[index].size()
                                                 : 1),
                                5);
            roots = LLVM::InsertValueOp::create(
                initializerBuilder, location, roots, value,
                ArrayRef<int64_t>{static_cast<int64_t>(index)});
          }
          return roots;
        });
  }
  Type clockKernelType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i64, i64, pointer, i32, i32, pointer});
  if (!clockKernels.empty()) {
    Type clocksType =
        LLVM::LLVMArrayType::get(clockKernelType, clockKernels.size());
    makeConstantGlobal(
        module, location, clocksType, clockKernelsName, LLVM::Linkage::Internal,
        8, [&](OpBuilder &initializerBuilder) {
          Value clocks =
              LLVM::ZeroOp::create(initializerBuilder, location, clocksType);
          for (auto [index, kernel] : llvm::enumerate(clockKernels)) {
            Value value = LLVM::ZeroOp::create(initializerBuilder, location,
                                               clockKernelType);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i32,
                                             kernel.staticState),
                                0);
            value = insertValue(
                initializerBuilder, location, value,
                llvmConstant(initializerBuilder, location, i32, kernel.edge),
                1);
            value = insertValue(
                initializerBuilder, location, value,
                llvmConstant(initializerBuilder, location, i64, kernel.lowBit),
                2);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i64,
                                             kernel.bitWidth),
                                3);
            value = insertValue(initializerBuilder, location, value,
                                LLVM::AddressOfOp::create(initializerBuilder,
                                                          location, pointer,
                                                          evalModelIngressName),
                                4);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i32,
                                             ingressWordCount(kernel)),
                                5);
            value =
                insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32,
                                         readyLayout.hasSummaries()
                                             ? runtime::dirtyClockKernelReadySet
                                             : 0),
                            6);
            value = insertValue(initializerBuilder, location, value,
                                LLVM::AddressOfOp::create(initializerBuilder,
                                                          location, pointer,
                                                          kernel.activeName),
                                7);
            clocks = LLVM::InsertValueOp::create(
                initializerBuilder, location, clocks, value,
                ArrayRef<int64_t>{static_cast<int64_t>(index)});
          }
          return clocks;
        });
  }
  Type mergedFragmentType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i32, i32, i32, i32, pointer});
  if (!mergedFragments.empty()) {
    Type mergedType =
        LLVM::LLVMArrayType::get(mergedFragmentType, mergedFragments.size());
    makeConstantGlobal(
        module, location, mergedType, mergedFragmentsName,
        LLVM::Linkage::Internal, 8, [&](OpBuilder &initializerBuilder) {
          Value merged =
              LLVM::ZeroOp::create(initializerBuilder, location, mergedType);
          for (auto [index, record] : llvm::enumerate(mergedFragments)) {
            Value value = LLVM::ZeroOp::create(initializerBuilder, location,
                                               mergedFragmentType);
            const uint32_t fields[] = {record.actor_slot,   record.continuation,
                                       record.kernel,       record.bit,
                                       record.compute_node, record.flags};
            for (unsigned field = 0; field != std::size(fields); ++field)
              value = insertValue(initializerBuilder, location, value,
                                  llvmConstant(initializerBuilder, location,
                                               i32, fields[field]),
                                  field);
            Value execute =
                mergedExecutors[index].empty()
                    ? LLVM::ZeroOp::create(initializerBuilder, location,
                                           pointer)
                          .getResult()
                    : LLVM::AddressOfOp::create(initializerBuilder, location,
                                                pointer, mergedExecutors[index])
                          .getResult();
            value =
                insertValue(initializerBuilder, location, value, execute, 6);
            merged = LLVM::InsertValueOp::create(
                initializerBuilder, location, merged, value,
                ArrayRef<int64_t>{static_cast<int64_t>(index)});
          }
          return merged;
        });
  }
  Type actorRootType =
      LLVM::LLVMStructType::getLiteral(context, {i32, i32, i32, i32, i64, i64});
  if (!actorRoots.empty()) {
    Type entriesType =
        LLVM::LLVMArrayType::get(actorRootType, actorRoots.size());
    SmallVector<Attribute> rows;
    rows.reserve(actorRoots.size());
    for (const auto &entry : actorRoots)
      rows.push_back(
          integerStructAttr(cast<LLVM::LLVMStructType>(actorRootType),
                            {entry.actor_slot, entry.static_state, entry.flags,
                             0, entry.low_bit, entry.bit_width}));
    makeConstantGlobal(module, location, entriesType, actorRootsName,
                       LLVM::Linkage::Internal, 8,
                       ArrayAttr::get(context, rows));
  }

  Type periodicAliasType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i32, i32, i64, i64, i64});
  if (!periodicAliases.empty()) {
    Type aliasesType =
        LLVM::LLVMArrayType::get(periodicAliasType, periodicAliases.size());
    SmallVector<Attribute> rows;
    rows.reserve(periodicAliases.size());
    for (const auto &alias : periodicAliases)
      rows.push_back(integerStructAttr(
          cast<LLVM::LLVMStructType>(periodicAliasType),
          {alias.getSourceStaticState(), alias.getForwardingActorSlot(),
           alias.getForwardingContinuation(), alias.getTargetStaticState(),
           alias.getSourceBitOffset(), alias.getTargetBitOffset(),
           alias.getDriverBitOffset()}));
    makeConstantGlobal(module, location, aliasesType, periodicAliasesName,
                       LLVM::Linkage::Internal, 8,
                       ArrayAttr::get(context, rows));
  }
}

} // namespace talos::detail
