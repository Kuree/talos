//===- NativeGlobalInitializers.cpp - Balanced constant trees ------------===//

#include "talos/Conversion/Passes.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Target/LLVMIR/TypeToLLVM.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cstdint>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_BALANCENATIVEGLOBALINITIALIZERSPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

/// LLVM folds each insertvalue in a global initializer into a new constant.
/// A flat N-element table therefore repeatedly copies N elements. Construct
/// the same contiguous storage as a tree with at most 64 fields per node.
/// The caller proves that adding unpacked structs preserves ABI alignment.
/// Every child then contains a whole number of array elements, so their
/// offsets and allocation sizes stay unchanged without extra padding.
Value buildNativeConstantTree(OpBuilder &builder, Location location,
                              Type elementType, ArrayRef<Value> values) {
  constexpr uint64_t fanout = 64;
  if (values.size() <= fanout) {
    auto type = LLVM::LLVMArrayType::get(elementType, values.size());
    Value array = LLVM::ZeroOp::create(builder, location, type);
    for (auto [index, value] : llvm::enumerate(values))
      if (value)
        array = LLVM::InsertValueOp::create(
            builder, location, array, value,
            ArrayRef<int64_t>{static_cast<int64_t>(index)});
    return array;
  }
  uint64_t span = fanout;
  while (llvm::divideCeil(values.size(), span) > fanout)
    span *= fanout;
  SmallVector<Value> children;
  SmallVector<Type> types;
  for (size_t offset = 0; offset < values.size(); offset += span) {
    Value child = buildNativeConstantTree(
        builder, location, elementType,
        values.slice(offset, std::min<uint64_t>(span, values.size() - offset)));
    children.push_back(child);
    types.push_back(child.getType());
  }
  auto type = LLVM::LLVMStructType::getLiteral(builder.getContext(), types);
  Value aggregate = LLVM::ZeroOp::create(builder, location, type);
  for (auto [index, child] : llvm::enumerate(children))
    aggregate = LLVM::InsertValueOp::create(
        builder, location, aggregate, child,
        ArrayRef<int64_t>{static_cast<int64_t>(index)});
  return aggregate;
}

class BalanceNativeGlobalInitializersPass final
    : public impl::BalanceNativeGlobalInitializersPassBase<
          BalanceNativeGlobalInitializersPass> {
public:
  using Base::Base;

  void runOnOperation() override {
    ModuleOp module = getOperation();
    auto attr = module->getAttrOfType<StringAttr>("llvm.data_layout");
    if (!attr || attr.getValue().empty()) {
      markAllAnalysesPreserved();
      return;
    }
    auto parsed = llvm::DataLayout::parse(attr.getValue());
    if (!parsed) {
      module.emitError() << "invalid llvm.data_layout: "
                         << llvm::toString(parsed.takeError());
      return signalPassFailure();
    }
    unsigned changed = balanceNativeGlobalInitializers(module, *parsed);
    if (native::has<native::DebugTiming>(module))
      llvm::errs() << "talos native balanced global initializers: " << changed
                   << '\n';
    if (!changed)
      markAllAnalysesPreserved();
  }
};

} // namespace

unsigned balanceNativeGlobalInitializers(ModuleOp module,
                                         const llvm::DataLayout &layout) {
  llvm::LLVMContext llvmContext;
  LLVM::TypeToLLVMIRTranslator types(llvmContext);
  unsigned changed = 0;
  for (auto global : module.getOps<LLVM::GlobalOp>()) {
    auto array = dyn_cast<LLVM::LLVMArrayType>(global.getGlobalType());
    auto &region = global.getInitializerRegion();
    if (!array || array.getNumElements() < 256 || !global.getConstant() ||
        region.empty() || !region.hasOneBlock() ||
        (global.getLinkage() != LLVM::Linkage::Internal &&
         global.getLinkage() != LLVM::Linkage::Private))
      continue;
    // A target can impose a minimum struct alignment greater than the
    // element's alignment. Reject it before changing the global's type:
    // otherwise the new aggregate can introduce padding or alignment.
    llvm::Type *element = types.translateType(array.getElementType());
    if (!element || !element->isSized() ||
        layout.getABITypeAlign(element) !=
            layout.getABITypeAlign(llvm::StructType::get(
                llvmContext, ArrayRef<llvm::Type *>{element})))
      continue;
    auto result = dyn_cast<LLVM::ReturnOp>(region.front().getTerminator());
    if (!result || result.getNumOperands() != 1)
      continue;
    Value value = result.getOperand(0);
    SmallVector<LLVM::InsertValueOp> inserts;
    SmallVector<Value> values(array.getNumElements());
    bool supported = true;
    while (auto insert = value.getDefiningOp<LLVM::InsertValueOp>()) {
      auto position = insert.getPosition();
      if (!value.hasOneUse() || position.size() != 1 || position[0] < 0 ||
          uint64_t(position[0]) >= values.size()) {
        supported = false;
        break;
      }
      // Walk backwards, retaining the final assignment to each element.
      if (!values[position[0]])
        values[position[0]] = insert.getValue();
      inserts.push_back(insert);
      value = insert.getContainer();
    }
    if (!supported || inserts.size() < 256 ||
        !value.getDefiningOp<LLVM::ZeroOp>())
      continue;
    OpBuilder builder(result);
    Value tree = buildNativeConstantTree(builder, global.getLoc(),
                                         array.getElementType(), values);
    global.setGlobalType(tree.getType());
    result->setOperand(0, tree);
    for (auto insert : inserts)
      insert.erase();
    if (value.use_empty())
      value.getDefiningOp()->erase();
    ++changed;
  }
  return changed;
}

} // namespace talos
