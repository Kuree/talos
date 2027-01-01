//===- NativeExecutionCounts.h - Opt-in generated execution diagnostics
//----===//

#ifndef TALOS_DRIVER_NATIVEEXECUTIONCOUNTS_H
#define TALOS_DRIVER_NATIVEEXECUTIONCOUNTS_H

#include "talos/Dialect/Native/NativeRuntimeEntries.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"

namespace talos::driver::detail {

/// The LLVM IR type of `entry`'s prototype in the native runtime catalog.
inline llvm::FunctionType *
getNativeRuntimeIRFunctionType(llvm::LLVMContext &context,
                               NativeRuntimeEntry entry) {
  auto convert = [&](native_runtime::Type type) -> llvm::Type * {
    switch (type) {
    case native_runtime::V:
      return llvm::Type::getVoidTy(context);
    case native_runtime::I1:
      return llvm::Type::getInt1Ty(context);
    case native_runtime::I8:
      return llvm::Type::getInt8Ty(context);
    case native_runtime::I16:
      return llvm::Type::getInt16Ty(context);
    case native_runtime::I32:
      return llvm::Type::getInt32Ty(context);
    case native_runtime::I64:
      return llvm::Type::getInt64Ty(context);
    case native_runtime::F32:
      return llvm::Type::getFloatTy(context);
    case native_runtime::F64:
      return llvm::Type::getDoubleTy(context);
    case native_runtime::Ptr:
      return llvm::PointerType::getUnqual(context);
    }
    llvm_unreachable("unknown native runtime type");
  };
  llvm::ArrayRef<native_runtime::Type> signature =
      getNativeRuntimeSignature(entry);
  llvm::SmallVector<llvm::Type *> parameters;
  for (native_runtime::Type parameter : signature.drop_front())
    parameters.push_back(convert(parameter));
  return llvm::FunctionType::get(convert(signature.front()), parameters,
                                 /*isVarArg=*/false);
}

/// Counts generated function entries before native optimization/partitioning.
/// Coroutine ramps (before splitting) also count their entries and resumes,
/// each split by whether simulation time is zero, as `<ramp>#entry@0`,
/// `#entry@later`, `#resume@0` and `#resume@later`.
/// This is deliberately opt-in: ordinary modules gain no counters, branches,
/// runtime hooks or report strings. Counts describe the instrumented execution,
/// not timing or instruction costs of an uninstrumented binary.
inline bool addNativeExecutionCounts(llvm::Module &module) {
  llvm::Function *main = module.getFunction("main");
  if (!main || main->isDeclaration())
    return false;
  llvm::SmallVector<llvm::Function *> functions;
  for (llvm::Function &function : module) {
    llvm::StringRef name = function.getName();
    if (!function.isDeclaration() &&
        (name.starts_with("__talos_eval_ranked_group_") ||
         name.starts_with("__talos_direct_fragment_") ||
         name == "__talos_eval_dispatch_v1" ||
         name.starts_with("__talos_aot_static_nba_commit") ||
         name.contains(".__talos_eval_body_") ||
         name.ends_with(".__talos_coro_ramp")))
      functions.push_back(&function);
  }
  if (functions.empty())
    return true;
  llvm::sort(functions, [](llvm::Function *a, llvm::Function *b) {
    return a->getName() < b->getName();
  });
  llvm::LLVMContext &context = module.getContext();
  llvm::IRBuilder<> builder(context);
  llvm::Type *i64 = builder.getInt64Ty();
  llvm::Type *pointer = builder.getPtrTy();
  // Each ramp has four counters: entry and resume, at time zero and later.
  llvm::SmallVector<std::string> counterNames;
  llvm::SmallVector<unsigned> firstCounter;
  for (llvm::Function *function : functions) {
    firstCounter.push_back(counterNames.size());
    if (!function->getName().ends_with(".__talos_coro_ramp")) {
      counterNames.push_back(function->getName().str());
      continue;
    }
    for (llvm::StringRef suffix :
         {"#entry@0", "#entry@later", "#resume@0", "#resume@later"})
      counterNames.push_back((function->getName() + suffix).str());
  }
  auto *countsType = llvm::ArrayType::get(i64, counterNames.size());
  auto *counts = new llvm::GlobalVariable(
      module, countsType, false, llvm::GlobalValue::InternalLinkage,
      llvm::ConstantAggregateZero::get(countsType), "__talos_execution_counts");
  counts->setAlignment(llvm::Align(8));
  // 0 at simulation time zero (or before a context exists), else 1.
  llvm::Function *phase = nullptr;
  if (llvm::GlobalVariable *current =
          module.getGlobalVariable("__talos_current_context", true)) {
    phase = llvm::Function::Create(llvm::FunctionType::get(i64, false),
                                   llvm::GlobalValue::InternalLinkage,
                                   "__talos_execution_phase", module);
    phase->addFnAttr(llvm::Attribute::NoInline);
    auto *entry = llvm::BasicBlock::Create(context, "entry", phase);
    auto *query = llvm::BasicBlock::Create(context, "query", phase);
    auto *zero = llvm::BasicBlock::Create(context, "zero", phase);
    builder.SetInsertPoint(entry);
    llvm::Value *runtime = builder.CreateLoad(pointer, current);
    builder.CreateCondBr(builder.CreateIsNull(runtime), zero, query);
    builder.SetInsertPoint(query);
    constexpr NativeRuntimeEntry timeEntry = NativeRuntimeEntry::SchedulerTime;
    llvm::FunctionCallee time = module.getOrInsertFunction(
        getNativeRuntimeSymbol(timeEntry),
        getNativeRuntimeIRFunctionType(context, timeEntry));
    llvm::Value *now = builder.CreateCall(time, {runtime});
    builder.CreateRet(builder.CreateZExt(
        builder.CreateICmpNE(now, builder.getInt64(0)), i64));
    builder.SetInsertPoint(zero);
    builder.CreateRet(builder.getInt64(0));
  }
  // Volatile preserves each observation across inlining and loop transforms.
  // Simulation is single threaded; these are not atomics.
  auto count = [&](llvm::Instruction *before, unsigned counter, bool phased) {
    builder.SetInsertPoint(before);
    llvm::Value *index = builder.getInt64(counter);
    if (phased && phase)
      index = builder.CreateAdd(index, builder.CreateCall(phase));
    llvm::Value *address = builder.CreateInBoundsGEP(
        countsType, counts, {builder.getInt64(0), index});
    auto *old = builder.CreateLoad(i64, address);
    old->setVolatile(true);
    auto *store = builder.CreateStore(
        builder.CreateAdd(old, builder.getInt64(1)), address);
    store->setVolatile(true);
  };
  for (auto [function, first] : llvm::zip_equal(functions, firstCounter)) {
    bool ramp = function->getName().ends_with(".__talos_coro_ramp");
    count(&*function->getEntryBlock().getFirstInsertionPt(), first, ramp);
    if (!ramp)
      continue;
    // A non-final suspend's result 0 resumes the coroutine. Count on a new
    // block on that edge so blocks reached otherwise are not counted.
    llvm::SmallVector<std::pair<llvm::SwitchInst *, unsigned>> resumes;
    for (llvm::BasicBlock &block : *function)
      for (llvm::Instruction &instruction : block)
        if (auto *suspend = llvm::dyn_cast<llvm::IntrinsicInst>(&instruction);
            suspend &&
            suspend->getIntrinsicID() == llvm::Intrinsic::coro_suspend &&
            !llvm::cast<llvm::ConstantInt>(suspend->getArgOperand(1))->isOne())
          for (llvm::User *user : suspend->users())
            if (auto *dispatch = llvm::dyn_cast<llvm::SwitchInst>(user))
              for (auto handle : dispatch->cases())
                if (handle.getCaseValue()->isZero())
                  resumes.emplace_back(dispatch, handle.getSuccessorIndex());
    for (auto [dispatch, successor] : resumes) {
      llvm::BasicBlock *target = dispatch->getSuccessor(successor);
      auto *edge =
          llvm::BasicBlock::Create(context, "resume.count", function, target);
      llvm::UncondBrInst::Create(target, edge);
      dispatch->setSuccessor(successor, edge);
      for (llvm::PHINode &node : target->phis())
        node.setIncomingBlock(node.getBasicBlockIndex(dispatch->getParent()),
                              edge);
      count(edge->getTerminator(), first + 2, true);
    }
  }
  llvm::SmallVector<llvm::Constant *> names;
  for (const std::string &name : counterNames)
    names.push_back(builder.CreateGlobalString(name, "__talos_execution_name"));
  auto *namesType = llvm::ArrayType::get(builder.getPtrTy(), names.size());
  auto *nameTable = new llvm::GlobalVariable(
      module, namesType, true, llvm::GlobalValue::InternalLinkage,
      llvm::ConstantArray::get(namesType, names), "__talos_execution_names");
  auto *report = llvm::Function::Create(
      llvm::FunctionType::get(builder.getVoidTy(), false),
      llvm::GlobalValue::InternalLinkage, "__talos_execution_counts_report",
      module);
  report->addFnAttr(llvm::Attribute::NoInline);
  auto *entry = llvm::BasicBlock::Create(context, "entry", report);
  auto *loop = llvm::BasicBlock::Create(context, "loop", report);
  auto *print = llvm::BasicBlock::Create(context, "print", report);
  auto *next = llvm::BasicBlock::Create(context, "next", report);
  auto *done = llvm::BasicBlock::Create(context, "done", report);
  builder.SetInsertPoint(entry);
  llvm::Constant *format = builder.CreateGlobalString(
      "talos-execution-count\t%s\t%llu\n", "__talos_execution_format");
  auto printf = module.getOrInsertFunction(
      "printf", llvm::FunctionType::get(builder.getInt32Ty(),
                                        {builder.getPtrTy()}, true));
  builder.CreateBr(loop);
  builder.SetInsertPoint(loop);
  auto *index = builder.CreatePHI(i64, 2);
  index->addIncoming(builder.getInt64(0), entry);
  llvm::Value *value = builder.CreateLoad(
      i64, builder.CreateInBoundsGEP(countsType, counts,
                                     {builder.getInt32(0), index}));
  builder.CreateCondBr(builder.CreateICmpNE(value, builder.getInt64(0)), print,
                       next);
  builder.SetInsertPoint(print);
  llvm::Value *name = builder.CreateLoad(
      builder.getPtrTy(),
      builder.CreateInBoundsGEP(namesType, nameTable,
                                {builder.getInt32(0), index}));
  builder.CreateCall(printf, {format, name, value});
  builder.CreateBr(next);
  builder.SetInsertPoint(next);
  llvm::Value *incremented = builder.CreateAdd(index, builder.getInt64(1));
  index->addIncoming(incremented, next);
  builder.CreateCondBr(
      builder.CreateICmpULT(incremented, builder.getInt64(counterNames.size())),
      loop, done);
  builder.SetInsertPoint(done);
  builder.CreateRetVoid();
  // Report on every ordinary generated-main exit, after simulator output.
  // No destructor, foreign callback or second scheduler is installed.
  for (llvm::BasicBlock &block : *main)
    if (auto *ret = llvm::dyn_cast<llvm::ReturnInst>(block.getTerminator())) {
      builder.SetInsertPoint(ret);
      builder.CreateCall(report);
    }
  // Existing memory/speculation promises can also live on callers or call
  // sites. They describe the uninstrumented graph. Drop them before LLVM
  // recomputes effects, so an originally pure call cannot discard its count.
  for (llvm::Function &function : module) {
    if (function.isDeclaration())
      continue;
    function.removeFnAttr(llvm::Attribute::Memory);
    function.removeFnAttr(llvm::Attribute::Speculatable);
    for (llvm::BasicBlock &block : function)
      for (llvm::Instruction &instruction : block)
        if (auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction)) {
          llvm::Function *callee = call->getCalledFunction();
          if (callee && callee->isIntrinsic())
            continue;
          call->removeFnAttr(llvm::Attribute::Memory);
          call->removeFnAttr(llvm::Attribute::Speculatable);
        }
  }
  return true;
}

} // namespace talos::driver::detail

#endif
