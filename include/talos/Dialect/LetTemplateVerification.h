//===- LetTemplateVerification.h - Lexical let source expressions --------===//

#ifndef TALOS_DIALECT_LETTEMPLATEVERIFICATION_H
#define TALOS_DIALECT_LETTEMPLATEVERIFICATION_H

#include "talos/Dialect/SemanticTraits.h"
#include "mlir/IR/SymbolTable.h"

namespace talos::letsource {

template <typename Reference, typename Unary, typename Binary,
          typename Conditional, typename Concatenation>
bool isExpression(mlir::Operation &op) {
  return mlir::isa<Reference, Unary, Binary, Conditional, Concatenation>(op) ||
         op.hasTrait<mlir::OpTrait::SemanticExpressionNode>();
}

template <typename Let, typename Formal, typename Reference, typename Unary,
          typename Binary, typename Conditional, typename Concatenation,
          typename Template>
mlir::LogicalResult verifyTemplate(Template op) {
  auto *parent = op->getParentOp();
  auto formal = mlir::dyn_cast_if_present<Formal>(parent);
  if (!mlir::isa_and_nonnull<Let>(parent) &&
      (!formal || !mlir::isa_and_nonnull<Let>(formal->getParentOp()) ||
       !formal.getHasDefaultValue()))
    return op.emitOpError("requires a let declaration or defaulted formal");
  for (mlir::Operation &sibling : *op->getBlock())
    if (&sibling != op.getOperation() &&
        (mlir::isa<Template>(sibling) ||
         isExpression<Reference, Unary, Binary, Conditional,
                      Concatenation>(sibling)))
      return op.emitOpError("requires a unique lexical template expression");
  if (op.getBody().empty() || !llvm::hasSingleElement(op.getBody().front()) ||
      !isExpression<Reference, Unary, Binary, Conditional, Concatenation>(
          op.getBody().front().front()))
    return op.emitOpError("requires exactly one lexical expression");
  return mlir::success();
}

template <typename Template, typename Reference, typename Unary,
          typename Binary, typename Conditional, typename Concatenation,
          typename Op>
mlir::LogicalResult verifyExpression(Op op, size_t operands,
                                     bool variadic = false) {
  if (!mlir::isa_and_nonnull<Template, Unary, Binary, Conditional, Concatenation>(
          op->getParentOp()) ||
      op->hasAttr("semantic_type"))
    return op.emitOpError("requires an unbound let template expression");
  auto &body = op.getBody();
  size_t count = body.empty() ? 0 : body.front().getOperations().size();
  if (body.empty() || (variadic ? count < operands : count != operands) ||
      !llvm::all_of(body.front(), isExpression<Reference, Unary, Binary,
                                              Conditional, Concatenation>))
    return op.emitOpError("has invalid lexical operands");
  return mlir::success();
}

template <typename Template, typename Let, typename Formal, typename Ref>
mlir::LogicalResult verifyFormalReference(Ref op,
                                          mlir::SymbolTableCollection &symbols) {
  auto expression = op->template getParentOfType<Template>();
  auto *owner = expression ? expression->getParentOp() : nullptr;
  auto defaulted = mlir::dyn_cast_if_present<Formal>(owner);
  auto declaration =
      mlir::dyn_cast_if_present<Let>(defaulted ? defaulted->getParentOp() : owner);
  auto target = symbols.template lookupNearestSymbolFrom<Formal>(
      op, op.getFormalAttr());
  if (!declaration || !target || target->getParentOp() != declaration ||
      (defaulted && !target->isBeforeInBlock(defaulted)))
    return op.emitOpError("requires an exact visible formal of this let");
  return mlir::success();
}

} // namespace talos::letsource

#endif // TALOS_DIALECT_LETTEMPLATEVERIFICATION_H
