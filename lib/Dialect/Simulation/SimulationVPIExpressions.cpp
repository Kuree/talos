//===- SimulationVPIExpressions.cpp - Exact source expression inventory
//----===//

#include "SimulationVerifiers.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Dialect/Simulation/SimulationVPIConstantValues.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITemporalBounds.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Error.h"
#include <limits>
#include <map>
#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::sim {
namespace {
using Kind = reflection::VPIObjectKind;
using Relation = reflection::VPIRelationKind;
constexpr uint32_t concatOp = 33, multiConcatOp = 34;

bool assignmentMember(SimVPIDefinitionMemberDeclOp member) {
  return member.getVpiKind() == uint32_t(Kind::ParamAssign);
}
uint32_t sourceMemberKind(SimVPIDefinitionMemberDeclOp member) {
  return assignmentMember(member)
             ? uint32_t(member.getParamAssignType() ? Kind::TypeParameter
                                                    : Kind::Parameter)
             : member.getVpiKind();
}
bool originalSourceAvailable(SimVPIDefinitionMemberDeclOp member) {
  return assignmentMember(member) ? bool(member.getHasOriginalRhs())
                                  : bool(member.getHasOriginalDefault());
}
bool originalSourceUnavailable(SimVPIDefinitionMemberDeclOp member) {
  return assignmentMember(member) ? bool(member.getUnavailableRhs())
                                  : bool(member.getUnavailableDefault());
}
uint32_t originalSourceSelector(SimVPIDefinitionMemberDeclOp member) {
  return uint32_t(assignmentMember(member) ? Relation::RhsRel
                                           : Relation::ExprRel);
}

bool isFloating(VPITypeSemanticsAttr semantic) {
  return semantic && (semantic.getKind() == VPITypeKind::Real ||
                      semantic.getKind() == VPITypeKind::Realtime);
}

bool isRealArithmetic(SimVPIExpressionDeclOp expression) {
  return expression.getVpiKind() == uint32_t(Kind::Operation) &&
         isFloating(expression.getVpiTypeAttr()) &&
         reflection::vpiRealArithmeticArity(expression.getOpType().value_or(0));
}

FloatAttr floatingLiteralValue(SimVPIExpressionDeclOp expression) {
  if (!expression || !(expression->hasAttr("time_literal_spelling") ||
                       expression->hasAttr("real_literal_spelling")))
    return {};
  auto frozen = expression.getImmutableValueAttr();
  return frozen ? dyn_cast<FloatAttr>(frozen.getValue()) : FloatAttr{};
}

bool realSpellingMatchesValue(std::string_view spelling, FloatAttr value) {
  llvm::SmallString<64> digits;
  if (spelling.find('_') != std::string_view::npos) {
    for (char byte : spelling)
      if (byte != '_')
        digits.push_back(byte);
    spelling = digits.str();
  }
  llvm::APFloat parsed(llvm::APFloat::IEEEdouble());
  auto status = parsed.convertFromString(llvm::StringRef(spelling),
                                         llvm::APFloat::rmNearestTiesToEven);
  if (!status) {
    llvm::consumeError(status.takeError());
    return false;
  }
  return parsed.bitcastToAPInt() == value.getValue().bitcastToAPInt();
}

bool isIntegral(VPITypeSemanticsAttr semantic) {
  if (!semantic)
    return false;
  while (semantic.getKind() == VPITypeKind::PackedArray) {
    if (semantic.getChildren().size() != 1)
      return false;
    semantic = cast<VPITypeSemanticsAttr>(semantic.getChildren()[0]);
  }
  switch (semantic.getKind()) {
  case VPITypeKind::GenericIntegral:
  case VPITypeKind::Bit:
  case VPITypeKind::Logic:
  case VPITypeKind::Reg:
  case VPITypeKind::Byte:
  case VPITypeKind::ShortInt:
  case VPITypeKind::Int:
  case VPITypeKind::LongInt:
  case VPITypeKind::Integer:
  case VPITypeKind::Time:
    return true;
  default:
    return false;
  }
}

std::optional<uint64_t> integralWidth(VPITypeSemanticsAttr semantic) {
  if (!isIntegral(semantic))
    return std::nullopt;
  if (auto width = semantic.getBitWidth(); width && !width.getValue().isZero())
    return width.getValue().getZExtValue();
  uint64_t multiplier = 1;
  while (semantic.getKind() == VPITypeKind::PackedArray) {
    auto range = semantic.getRange().asArrayRef();
    if (range.size() != 2)
      return std::nullopt;
    uint64_t distance = range[0] >= range[1]
                            ? uint64_t(range[0]) - uint64_t(range[1])
                            : uint64_t(range[1]) - uint64_t(range[0]);
    if (distance == UINT64_MAX || multiplier > UINT64_MAX / (distance + 1))
      return std::nullopt;
    multiplier *= distance + 1;
    semantic = cast<VPITypeSemanticsAttr>(semantic.getChildren()[0]);
  }
  auto range = semantic.getRange().asArrayRef();
  uint64_t width = 0;
  if (range.size() == 2) {
    uint64_t distance = range[0] >= range[1]
                            ? uint64_t(range[0]) - uint64_t(range[1])
                            : uint64_t(range[1]) - uint64_t(range[0]);
    if (distance == UINT64_MAX)
      return std::nullopt;
    width = distance + 1;
  } else if (semantic.getKind() == VPITypeKind::Bit ||
             semantic.getKind() == VPITypeKind::Logic ||
             semantic.getKind() == VPITypeKind::Reg)
    width = 1;
  else {
    switch (semantic.getKind()) {
    case VPITypeKind::Byte:
      width = 8;
      break;
    case VPITypeKind::ShortInt:
      width = 16;
      break;
    case VPITypeKind::Int:
    case VPITypeKind::Integer:
      width = 32;
      break;
    case VPITypeKind::LongInt:
    case VPITypeKind::Time:
      width = 64;
      break;
    default:
      return std::nullopt;
    }
  }
  if (multiplier > UINT64_MAX / width)
    return std::nullopt;
  return multiplier * width;
}

struct Endpoint {
  Operation *operation = nullptr;
  uint32_t kind = 0;
  uint64_t scope = 0;
  Type type;
  VPITypeSemanticsAttr semantic;
  FrozenConstantAttr frozen;
  uint64_t width = 0;
  Endpoint() = default;
  Endpoint(Operation *operation, uint32_t kind, uint64_t scope, Type type = {},
           VPITypeSemanticsAttr semantic = {}, FrozenConstantAttr frozen = {})
      : operation(operation), kind(kind), scope(scope), type(type),
        semantic(semantic), frozen(frozen),
        width(type ? getPackedWidth(type).value_or(0)
                   : integralWidth(semantic).value_or(0)) {}
};
std::optional<VPIConstantValue> constantLeaf(const Endpoint &endpoint) {
  if (!endpoint.frozen ||
      (endpoint.kind != uint32_t(Kind::Constant) &&
       endpoint.kind != uint32_t(Kind::Parameter) &&
       endpoint.kind != uint32_t(Kind::SpecParam) &&
       endpoint.kind != uint32_t(Kind::EnumConst) &&
       !reflection::isVPILexicalFunctionCall(endpoint.kind)))
    return std::nullopt;
  auto planes = dyn_cast<ArrayAttr>(endpoint.frozen.getValue());
  if (!planes || planes.size() != 2)
    return std::nullopt;
  auto bits = dyn_cast<IntegerAttr>(planes[0]);
  auto unknown = dyn_cast<IntegerAttr>(planes[1]);
  if (!bits || !unknown || bits.getValue().getBitWidth() != endpoint.width ||
      unknown.getValue().getBitWidth() != endpoint.width)
    return std::nullopt;
  return VPIConstantValue{bits.getValue(), unknown.getValue()};
}
// Definition defaults are source occurrences, not an effective specialization.
// Keep their proof separate from value-typed instance expressions: the only
// untyped leaves are exact preceding Parameter declarations in this definition.
LogicalResult verifyDefinitionDefaults(SimDesignOp design) {
  SymbolTableCollection symbols;
  auto lookup = [&](VPIObjectRefAttr reference) -> Operation * {
    return reference.getKind() == VPIObjectRefKind::Symbol
               ? symbols.lookupSymbolIn(design, reference.getSymbol())
               : nullptr;
  };
  DenseMap<Operation *, SmallVector<SimVPIRelationDeclOp>> incoming, outgoing;
  DenseMap<Operation *, SimVPIDefinitionMemberDeclOp> roots;
  DenseSet<Operation *> concreteDefaults;
  for (auto source : design.getOps<SimVPIDefinitionTypeDefaultOp>()) {
    auto member = symbols.lookupSymbolIn<SimVPIDefinitionMemberDeclOp>(
        design, source.getMemberAttr());
    if (!member || !concreteDefaults.insert(member).second)
      return source.emitOpError("duplicates a concrete type default root");
  }
  SmallVector<SimVPIExpressionDeclOp> expressions;
  for (auto expression : design.getOps<SimVPIExpressionDeclOp>())
    if (expression.getDefinitionAttr())
      expressions.push_back(expression);
  for (auto relation : design.getOps<SimVPIRelationDeclOp>()) {
    Operation *source = lookup(relation.getSource());
    Operation *target = lookup(relation.getTarget());
    auto member = dyn_cast_or_null<SimVPIDefinitionMemberDeclOp>(source);
    auto computed = dyn_cast_or_null<SimVPIExpressionDeclOp>(source);
    auto targetComputed = dyn_cast_or_null<SimVPIExpressionDeclOp>(target);
    bool touchesDefinition =
        member || isa_and_nonnull<SimVPIDefinitionMemberDeclOp>(target) ||
        (computed && computed.getDefinitionAttr()) ||
        (targetComputed && targetComputed.getDefinitionAttr());
    if (!touchesDefinition)
      continue;
    if ((!member && (!computed || !computed.getDefinitionAttr())) ||
        (!isa_and_nonnull<SimVPIDefinitionMemberDeclOp>(target) &&
         (!targetComputed || !targetComputed.getDefinitionAttr())))
      return relation.emitOpError(
          "shared declaration symbols require an exact definition default");
    if (auto identifier = get<metadata::VpiExpressionIdentifier>(relation)) {
      auto leaf = dyn_cast<SimVPIDefinitionMemberDeclOp>(target);
      if (!computed || !leaf || identifier != leaf.getMemberNameAttr())
        return relation.emitOpError(
            "default identifier must match its exact declaration name");
    }
    incoming[target].push_back(relation);
    outgoing[source].push_back(relation);
    if (!member)
      continue;
    if ((sourceMemberKind(member) != uint32_t(Kind::Parameter) &&
         sourceMemberKind(member) != uint32_t(Kind::TypeParameter)) ||
        originalSourceUnavailable(member) || !originalSourceAvailable(member) ||
        relation.getSelector() != originalSourceSelector(member) ||
        relation.getMode() != VPIRelationMode::Handle || relation.getOrdinal())
      return relation.emitOpError(
          "definition default requires one available parameter Expr slot");
    if (outgoing[source].size() != 1)
      return relation.emitOpError("duplicates a definition default root");
    if (targetComputed) {
      if (sourceMemberKind(member) != uint32_t(Kind::Parameter))
        return relation.emitOpError(
            "type parameter default cannot be a value expression");
      roots[target] = member;
    } else {
      auto leaf = cast<SimVPIDefinitionMemberDeclOp>(target);
      if (leaf.getVpiKind() != sourceMemberKind(member) ||
          leaf.getDefinitionAttr() != member.getDefinitionAttr() ||
          leaf.getOrdinal() >= member.getOrdinal())
        return relation.emitOpError("default leaf must be an exact preceding "
                                    "parameter of the same kind");
    }
  }
  for (auto member : design.getOps<SimVPIDefinitionMemberDeclOp>())
    if (outgoing[member].size() + concreteDefaults.count(member) > 1 ||
        originalSourceAvailable(member) !=
            (outgoing[member].size() + concreteDefaults.count(member) == 1))
      return member.emitOpError(
          "original default fact requires exactly one source root");
  // Resolve the unique declaration root iteratively. Ownership remains a tree;
  // repeated references to declaration leaves do not participate in this walk.
  for (auto expression : expressions) {
    SmallVector<Operation *> path;
    DenseSet<Operation *> visiting;
    Operation *cursor = expression;
    while (!roots.count(cursor)) {
      if (!visiting.insert(cursor).second)
        return expression.emitOpError("definition default ownership is cyclic");
      path.push_back(cursor);
      auto current = dyn_cast<SimVPIExpressionDeclOp>(cursor);
      if (!current || !current.getDefinitionAttr() ||
          incoming[cursor].size() != 1)
        return expression.emitOpError(
            "definition default occurrence requires one exact owner");
      cursor = lookup(incoming[cursor].front().getSource());
    }
    auto owner = roots.lookup(cursor);
    for (Operation *node : path)
      roots[node] = owner;
  }
  for (auto expression : expressions) {
    auto declaration = roots.lookup(expression);
    if (!declaration || incoming[expression].size() != 1 ||
        expression.getDefinitionAttr() != declaration.getDefinitionAttr())
      return expression.emitOpError(
          "definition occurrence must match its declaring parameter");
    auto relation = incoming[expression].front();
    auto self = VPIObjectRefAttr::get(design.getContext(),
                                      FlatSymbolRefAttr::get(expression));
    if (relation.getTarget() != self ||
        relation.getSource() != expression.getOwner() ||
        relation.getSelector() != expression.getSelector() ||
        relation.getMode() != expression.getMode() ||
        relation.getOrdinal() != expression.getOrdinal())
      return expression.emitOpError(
          "definition occurrence requires its matching exact owner slot");
    bool literal = expression.getVpiKind() == uint32_t(Kind::Constant);
    if (!literal &&
        (!expression.getSourceOnly() ||
         (!reflection::findVPISourceOperator(*expression.getOpType()) &&
          *expression.getOpType() != 33 && *expression.getOpType() != 34)))
      return expression.emitOpError(
          "definition default requires an unbound value expression operator");
    auto children = outgoing[expression];
    llvm::sort(children, [](auto left, auto right) {
      return left.getOrdinal() < right.getOrdinal();
    });
    if ((literal && !children.empty()) ||
        (!literal && !reflection::validVPISourceOnlyArity(
                         *expression.getOpType(), children.size())))
      return expression.emitOpError(
          "definition default operator requires its exact ordered operands");
    for (auto [ordinal, child] : llvm::enumerate(children)) {
      if (child.getSelector() != uint32_t(Relation::OperandRel) ||
          child.getMode() != VPIRelationMode::Iterate ||
          child.getOrdinal() != ordinal)
        return child.emitOpError(
            "definition operands require dense source order");
      Operation *target = lookup(child.getTarget());
      if (auto leaf = dyn_cast<SimVPIDefinitionMemberDeclOp>(target)) {
        if (leaf.getVpiKind() != uint32_t(Kind::Parameter) ||
            leaf.getDefinitionAttr() != declaration.getDefinitionAttr() ||
            leaf.getOrdinal() >= declaration.getOrdinal())
          return child.emitOpError(
              "default leaf must be an exact preceding value parameter");
      } else if (auto node = dyn_cast<SimVPIExpressionDeclOp>(target)) {
        if (node.getDefinitionAttr() != declaration.getDefinitionAttr() ||
            roots.lookup(node) != declaration)
          return child.emitOpError(
              "default child must belong to the exact declaration occurrence");
      } else
        return child.emitOpError("default operand has no source identity");
    }
  }
  return success();
}

} // namespace

LogicalResult SimVPIDefinitionTypeDefaultOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  if (!isVPIOriginalBuiltinTypeDefault(getOriginalType()))
    return emitOpError("requires an original anonymous builtin leaf typespec");
  if (auto location = getLoc()->findInstanceOf<FileLineColLoc>())
    if (location.getFilename().getValue().empty() ||
        location.getFilename().getValue().contains('\0') ||
        !location.getLine() || location.getLine() > INT32_MAX)
      return emitOpError("requires a valid original type source location");
  return success();
}

LogicalResult SimVPIDefinitionTypeDefaultOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  auto member = symbols.lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
      *this, getMemberAttr());
  if (!member || sourceMemberKind(member) != uint32_t(Kind::TypeParameter) ||
      !originalSourceAvailable(member) || originalSourceUnavailable(member))
    return emitOpError(
        "requires an available TypeParameter original default member");
  return success();
}

LogicalResult SimVPIExpressionDeclOp::verify() {
  if (!isa<SimDesignOp>((*this)->getParentOp()))
    return emitOpError("requires a simulation.design owner");
  for (auto [attribute, label] :
       {std::pair(getIdAttr(), "expression ID"),
        std::pair(getSelectorAttr(), "owner selector"),
        std::pair(getOrdinalAttr(), "owner ordinal")})
    if (attribute.getValue().isNegative())
      return emitOpError() << label << " must be nonnegative";
  if (getSelector() > UINT16_MAX || getOrdinal() > UINT32_MAX ||
      (getMode() == VPIRelationMode::Handle && getOrdinal() != 0))
    return emitOpError("owner relation slot is not encodable");
  if (bool(getScopeIdAttr()) == bool(getDefinitionAttr()) ||
      (getScopeIdAttr() && getScopeIdAttr().getValue().isNegative()))
    return emitOpError(
        "requires exactly one nonnegative scope or definition context");
  bool sourceOnly = getSourceOnly();
  bool lexicalCall = reflection::isVPILexicalFunctionCall(getVpiKind());
  auto spelling = (*this)->getAttrOfType<StringAttr>("lexical_system_call");
  auto timeQuery = spelling ? reflection::vpiTimeQuery(spelling.getValue())
                            : reflection::VPITimeQuery::None;
  if (getVpiKind() == uint32_t(Kind::SysFuncCall)) {
    if (!spelling ||
        reflection::lexicalSystemFunction(spelling.getValue()).empty() ||
        llvm::any_of(spelling.getValue(), [](unsigned char byte) {
          return byte < 32 || byte == 127;
        }))
      return emitOpError("requires a valid lexical system call spelling");
  } else if ((*this)->hasAttr("lexical_system_call")) {
    return emitOpError("system call spelling belongs to a lexical SysFuncCall");
  }
  if (lexicalCall && (getDefinitionAttr() || getMatchedSubjectAttr() ||
                      sourceOnly || getSourceFlagsAttr()))
    return emitOpError("requires exact lexical function call metadata");
  auto enumTypespec = get<metadata::VpiEnumTypespec>(*this);
  if (enumTypespec) {
    auto owner = SymbolTable::lookupNearestSymbolFrom<SimVPITypespecDeclOp>(
        *this, enumTypespec);
    if (getVpiKind() != uint32_t(Kind::Constant) || sourceOnly ||
        getDefinitionAttr() || !owner ||
        owner.getTargetType().getKind() != VPITypeKind::Enum ||
        owner.getTargetType() != getVpiTypeAttr() ||
        (*this)->hasAttr("unbased_literal_spelling") ||
        (*this)->hasAttr("time_literal_spelling") ||
        (*this)->hasAttr("real_literal_spelling"))
      return emitOpError("enum constant must retain its exact enum typespec");
  }
  if (get<metadata::VpiStringConstant>(*this) &&
      (getVpiKind() != uint32_t(Kind::Constant) || sourceOnly ||
       getDefinitionAttr() || enumTypespec ||
       (*this)->hasAttr("unbased_literal_spelling") ||
       (*this)->hasAttr("time_literal_spelling") ||
       (*this)->hasAttr("real_literal_spelling")))
    return emitOpError("string constant must be a typed literal constant");
  uint32_t flags = getSourceFlags().value_or(0);
  bool zero = reflection::isVPIZeroReplication(getVpiKind(),
                                               getOpType().value_or(0), flags);
  if (flags == reflection::expressionZeroReplication &&
      (!zero || !sourceOnly || getDefinitionAttr()))
    return emitOpError(
        "zero replication requires source-only instance metadata");
  auto timeSpelling = (*this)->getAttr("time_literal_spelling");
  auto realSpelling = (*this)->getAttr("real_literal_spelling");
  uint16_t unbasedCode = 0;
  if (auto rawSpelling = (*this)->getAttr("unbased_literal_spelling")) {
    auto spelling = dyn_cast<StringAttr>(rawSpelling);
    if (spelling)
      unbasedCode = reflection::vpiUnbasedLiteralCode(spelling.getValue());
    if (!unbasedCode || getVpiKind() != uint32_t(Kind::Constant) ||
        sourceOnly || timeSpelling || realSpelling)
      return emitOpError(
          "requires a typed constant with an exact unbased literal digit");
  }
  if (reflection::isVPIClockingReference(getVpiKind()) ||
      (*this)->hasAttr("clocking_reference_name")) {
    auto name = (*this)->getAttrOfType<StringAttr>("clocking_reference_name");
    if (!reflection::isVPIClockingReference(getVpiKind()) || !name ||
        name.empty() || name.getValue().contains('\0') || !sourceOnly ||
        getDefinitionAttr() || getTypeAttr() || getVpiTypeAttr() ||
        getImmutableValueAttr() || getOpTypeAttr() ||
        getIndexedDirectionAttr() || getSourceFlagsAttr() ||
        getMatchedSubjectAttr())
      return emitOpError(
          "clocking reference requires exact source-only name metadata");
    return success();
  }
  if (timeSpelling || realSpelling) {
    auto text =
        dyn_cast<StringAttr>(timeSpelling ? timeSpelling : realSpelling);
    std::string_view source =
        text ? std::string_view(text.getValue()) : std::string_view();
    auto value = floatingLiteralValue(*this);
    auto type = getTypeAttr();
    auto semantics = getVpiTypeAttr();
    if (getVpiKind() != uint32_t(Kind::Constant) || sourceOnly ||
        getMatchedSubjectAttr() || getOpTypeAttr() ||
        getIndexedDirectionAttr() || getSourceFlagsAttr() ||
        (timeSpelling && realSpelling) ||
        !(timeSpelling ? reflection::isVPITimeLiteralSpelling(source)
                       : reflection::isVPIRealLiteralSpelling(source)) ||
        !type || !type.getValue().isF64() || !semantics ||
        semantics.getKind() !=
            (timeSpelling ? VPITypeKind::Realtime : VPITypeKind::Real) ||
        !value || value.getType() != type.getValue() ||
        getImmutableValueAttr().getIsSigned() ||
        value.getValue().isNegative() ||
        (timeSpelling ? !value.getValue().isFinite()
                      : !realSpellingMatchesValue(source, value)))
      return emitOpError(timeSpelling ? "time literal requires its exact "
                                        "realtime value and source spelling"
                                      : "real literal requires its exact real "
                                        "value and source spelling");
    return verifyVPITypeSemantics([&] { return emitOpError(); },
                                  type.getValue(), semantics);
  }
  if (getMatchedSubjectAttr()) {
    if (!sourceOnly || getDefinitionAttr() || getTypeAttr() ||
        getVpiTypeAttr() || getImmutableValueAttr() || getOpTypeAttr() ||
        getIndexedDirectionAttr() || getSourceFlagsAttr() ||
        !(reflection::isVPIAssertionFormal(getVpiKind()) ||
          reflection::findVPITraversal(getVpiKind(),
                                       uint32_t(Relation::MatchItemRel),
                                       reflection::VPITraversalMode::Iterate)))
      return emitOpError("requires an exact source-only match-item projection");
    return success();
  }
  if (reflection::isVPIMatchAssignment(getVpiKind())) {
    if (!sourceOnly || getDefinitionAttr() || getTypeAttr() ||
        getVpiTypeAttr() || getImmutableValueAttr() ||
        getIndexedDirectionAttr() || getSourceFlagsAttr() ||
        getSelector() != uint32_t(Relation::MatchItemRel) ||
        getMode() != VPIRelationMode::Iterate ||
        !reflection::vpiMatchAssignmentArity(getOpType().value_or(0)))
      return emitOpError("requires an exact source-only match assignment");
    return success();
  }
  bool unbounded = sourceOnly && getVpiKind() == uint32_t(Kind::Constant);
  bool oneStep = unbounded && flags == reflection::expressionOneStep;
  // IEEE 1800-2023 37.42 detail 8: null and an omitted argument occur only as
  // system task or function arguments.
  bool nullConstant = unbounded && flags == reflection::expressionNullConstant;
  bool systemArgument = getSelector() == uint32_t(Relation::ArgumentRel) &&
                        getMode() == VPIRelationMode::Iterate &&
                        !getDefinitionAttr();
  if (nullConstant || getOpType() == reflection::vpiNullOperation) {
    auto call = getOwner().getKind() == VPIObjectRefKind::Symbol
                    ? SymbolTable::lookupNearestSymbolFrom<SimVPICallDeclOp>(
                          *this, getOwner().getSymbol())
                    : SimVPICallDeclOp{};
    if (!sourceOnly || !systemArgument || !call ||
        (call.getVpiKind() != uint32_t(Kind::SysTaskCall) &&
         call.getVpiKind() != uint32_t(Kind::SysFuncCall)))
      return emitOpError("null and an omitted argument require a source-only "
                         "system call argument slot");
  }
  bool minTypMax = getOpType() == reflection::vpiMinTypMaxOperation;
  if (getOpType() == reflection::vpiPathDelayListOperation &&
      (getVpiKind() != uint32_t(Kind::Operation) || !sourceOnly ||
       getDefinitionAttr() || flags ||
       getSelector() != uint32_t(Relation::DelayRel) ||
       getMode() != VPIRelationMode::Handle))
    return emitOpError("delay list requires a source-only timing slot");
  if (minTypMax && (sourceOnly || getDefinitionAttr() ||
                    reflection::vpiMinTypMaxOperand(flags) >= 3))
    return emitOpError(
        "min/typ/max requires a selected phase and typed result");
  if (oneStep && (getMode() != VPIRelationMode::Handle ||
                  (getSelector() != uint32_t(Relation::DelayRel) &&
                   getSelector() != uint32_t(Relation::OutputSkewRel))))
    return emitOpError(
        "one-step constant requires a delay or clocking skew slot");
  bool assertionStructure =
      reflection::isVPIStructuredAssertionExpression(getVpiKind());
  if (assertionStructure && !lexicalCall &&
      (!sourceOnly || getDefinitionAttr()))
    return emitOpError(
        "assertion structure requires source-only instance metadata");
  if (sourceOnly) {
    if ((!unbounded && !assertionStructure &&
         getVpiKind() != uint32_t(Kind::Operation)) ||
        getTypeAttr() || getVpiTypeAttr() || getImmutableValueAttr() ||
        (unbounded && getDefinitionAttr()))
      return emitOpError(
          "source_only requires an Operation or unbounded Constant without "
          "result types or stored value");
  } else {
    auto type = getTypeAttr();
    auto semantics = getVpiTypeAttr();
    bool floating =
        (minTypMax && isFloating(semantics)) || isRealArithmetic(*this) ||
        timeQuery == reflection::VPITimeQuery::Realtime;
    if (timeQuery != reflection::VPITimeQuery::None) {
      if (!semantics || !type || getImmutableValueAttr() ||
          (floating ? !isFloating(semantics)
                    : semantics.getIsSigned() ||
                          integralWidth(semantics) !=
                              (timeQuery == reflection::VPITimeQuery::Time
                                   ? 64u : 32u)))
        return emitOpError("simulation time query requires its exact return type");
    } else if (spelling && (!semantics || !semantics.getIsSigned() ||
                     (semantics.getKind() != VPITypeKind::Integer &&
                      semantics.getKind() != VPITypeKind::Int) ||
                     integralWidth(semantics) != 32))
      return emitOpError("lexical system call requires a signed 32-bit result");
    if (!type || (floating ? (!type.getValue().isF64() || getDefinitionAttr())
                           : ((!isIntegral(semantics) && !enumTypespec) ||
                              !getPackedScalarType(type.getValue()) ||
                              !getPackedWidth(type.getValue()).value_or(0))))
      return emitOpError(
          floating ? "floating arithmetic requires an f64 instance result"
                   : "requires an exact fixed integral result type");
    if (failed(verifyVPITypeSemantics([&] { return emitOpError(); },
                                      getTypeAttr().getValue(),
                                      getVpiTypeAttr())))
      return failure();
  }
  auto kind = static_cast<Kind>(getVpiKind());
  auto member = get<metadata::VpiExpressionMemberIndex>(*this);
  if (member &&
      (sourceOnly || getDefinitionAttr() || member.getUInt() >= UINT16_MAX ||
       !reflection::isVPIExpressionMember(getVpiKind(), 1) ||
       getVpiKind() != vpiKindForStorage(getVpiTypeAttr())))
    return emitOpError(
        "member selection requires an exact typed variable result");
  if (kind != Kind::Constant && kind != Kind::Operation &&
      kind != Kind::VarSelect && !member && kind != Kind::PartSelect &&
      kind != Kind::IndexedPartSelect &&
      !reflection::isVPIBitSelection(getVpiKind()) && !assertionStructure)
    return emitOpError("unsupported exact expression kind");
  if ((!lexicalCall && ((kind == Kind::Constant && !sourceOnly) !=
                        bool(getImmutableValueAttr()))) ||
      (kind == Kind::Operation) != bool(getOpTypeAttr()) ||
      (kind == Kind::IndexedPartSelect) != bool(getIndexedDirectionAttr()))
    return emitOpError(
        "literal, operator and selection metadata must match kind");
  if (auto value = getImmutableValueAttr();
      value && (value.getType() != getTypeAttr().getValue() ||
                value.getIsSigned() != getVpiTypeAttr().getIsSigned()))
    return emitOpError("literal planes must match the exact result type");
  if (unbasedCode) {
    auto planes = dyn_cast<ArrayAttr>(getImmutableValueAttr().getValue());
    auto projected = getVpiTypeAttr().getProjected();
    uint32_t expected = reflection::vpiUnbasedLiteralPlanes(
        unbasedCode, getVpiTypeAttr().getIsFourState() &&
                         !(projected && projected.getValue()));
    if (!planes || planes.size() != 2)
      return emitOpError(
          "unbased literal requires packed value and unknown planes");
    for (unsigned index = 0; index != 2; ++index) {
      auto plane = dyn_cast<IntegerAttr>(planes[index]);
      if (!plane || ((expected >> index) & 1 ? !plane.getValue().isAllOnes()
                                             : !plane.getValue().isZero()))
        return emitOpError(
            "unbased literal planes must match the written fill digit");
    }
  }
  if (auto operation = getOpType();
      operation && !sourceOnly && *operation != concatOp &&
      *operation != multiConcatOp &&
      reflection::integralOperatorRule(*operation) ==
          reflection::VPIIntegralOperatorRule::Unsupported)
    return emitOpError("unsupported exact expression operator");
  if (flags && !oneStep && !nullConstant && !minTypMax &&
      (!sourceOnly || getDefinitionAttr() ||
       !(kind == Kind::Operation
             ? (flags == reflection::expressionLetTemplate ||
                flags == reflection::expressionLexicalBound || zero ||
                reflection::validExpressionSourceFlags(flags))
             : reflection::validVPIAssertionStructureFlags(getVpiKind(),
                                                           flags))))
    return emitOpError("invalid source flags on assertion expression");
  if (!minTypMax && (flags & reflection::expressionTemporal)) {
    uint32_t code = *getOpType();
    const bool strength = flags & reflection::expressionStrengthKnown;
    if ((reflection::vpiTemporalOperatorHasStrength(code) && !strength) ||
        (strength && !reflection::vpiTemporalOperatorHasStrength(code) &&
         !reflection::vpiTemporalSequenceOperator(code)))
      return emitOpError("invalid strength for the temporal operation");
  }
  if (auto direction = getIndexedDirection();
      direction && *direction != 1 && *direction != 2)
    return emitOpError(
        "indexed selection direction must be positive or negative");
  return success();
}

LogicalResult
SimVPIExpressionDeclOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if (getDefinitionAttr() &&
      !symbols.lookupNearestSymbolFrom<SimVPIDefinitionDeclOp>(
          *this, getDefinitionAttr()))
    return emitOpError(
        "definition context must name an exact source definition");
  if (getOwner().getKind() == VPIObjectRefKind::Symbol &&
      !symbols.lookupNearestSymbolFrom(*this, getOwner().getSymbol()))
    return emitOpError("references an unknown expression owner");
  if (auto subject = getMatchedSubjectAttr();
      subject && subject.getKind() == VPIObjectRefKind::DefinitionMember)
    return verifyVPIDefinitionMemberRef(
        *this, (*this)->getParentOfType<SimDesignOp>(), subject, symbols);
  return success();
}

LogicalResult verifyVPIExpressionInventory(SimDesignOp design) {
  if (failed(verifyDefinitionDefaults(design)))
    return failure();
  SymbolTableCollection referenceSymbols;
  std::optional<DenseSet<Attribute>> caseItems;
  SmallVector<std::pair<SimVPIRelationDeclOp, SimVPIObjectAnchorOp>>
      primitiveDelays;
  bool hasClockingSkew = false;
  for (auto relation : design.getOps<SimVPIRelationDeclOp>()) {
    hasClockingSkew |=
        relation.getSelector() == uint32_t(Relation::InputSkewRel) ||
        relation.getSelector() == uint32_t(Relation::OutputSkewRel);
    if (relation.getSelector() == uint32_t(Relation::DelayRel) &&
        relation.getSource().getKind() == VPIObjectRefKind::Symbol)
      if (auto anchor =
              referenceSymbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
                  relation, relation.getSource().getSymbol());
          anchor && reflection::isVPIPrimitiveDelayOwner(anchor.getVpiKind()))
        primitiveDelays.emplace_back(relation, anchor);
    if (relation.getSelector() == uint32_t(Relation::MatchItemRel)) {
      auto source = relation.getSource();
      auto projection =
          source.getKind() == VPIObjectRefKind::Symbol
              ? referenceSymbols
                    .lookupNearestSymbolFrom<SimVPIExpressionDeclOp>(
                        relation, source.getSymbol())
              : SimVPIExpressionDeclOp{};
      if (!projection || !projection.getMatchedSubjectAttr())
        return relation.emitOpError("match items require a source projection");
    }
    if (relation.getTarget().getKind() != VPIObjectRefKind::DefinitionMember ||
        relation.getMode() == VPIRelationMode::Handle)
      continue;
    auto source = relation.getSource();
    auto computed =
        source.getKind() == VPIObjectRefKind::Symbol
            ? referenceSymbols.lookupNearestSymbolFrom<SimVPIExpressionDeclOp>(
                  relation, source.getSymbol())
            : SimVPIExpressionDeclOp{};
    bool caseLabel = source.getKind() == VPIObjectRefKind::Statement &&
                     relation.getSelector() == uint32_t(Relation::ExprRel);
    if (caseLabel) {
      if (!caseItems) {
        caseItems.emplace();
        for (auto statement : design.getOps<SimStatementDeclOp>())
          if (statement.getVpiKind() == uint32_t(Kind::CaseItem))
            caseItems->insert(statement.getIdAttr());
      }
      caseLabel = caseItems->contains(source.getId());
    }
    auto call =
        source.getKind() == VPIObjectRefKind::Symbol
            ? referenceSymbols.lookupNearestSymbolFrom<SimVPICallDeclOp>(
                  relation, source.getSymbol())
            : SimVPICallDeclOp{};
    bool callArgument =
        call &&
        (call.getVpiKind() == uint32_t(Kind::FuncCall) ||
         call.getVpiKind() == uint32_t(Kind::TaskCall) ||
         call.getUserTaskSlotAttr()) &&
        relation.getSelector() == uint32_t(Relation::ArgumentRel);
    auto anchor =
        source.getKind() == VPIObjectRefKind::Symbol
            ? referenceSymbols.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
                  relation, source.getSymbol())
            : SimVPIObjectAnchorOp{};
    bool propertyArgument =
        anchor && anchor.getVpiKind() == uint32_t(Kind::PropertyInst) &&
        relation.getSelector() == uint32_t(Relation::ArgumentRel);
    if (!computed && !caseLabel && !callArgument && !propertyArgument)
      return relation.emitOpError("contextual declaration root requires a "
                                  "singular, case-label or argument slot");
  }
  SmallVector<SimVPIExpressionDeclOp> expressions;
  DenseSet<uint64_t> allExpressionIDs;
  for (auto expression : design.getOps<SimVPIExpressionDeclOp>()) {
    if (!allExpressionIDs.insert(expression.getId()).second)
      return expression.emitOpError("duplicates an expression occurrence ID");
    if (!expression.getDefinitionAttr())
      expressions.push_back(expression);
  }
  if (expressions.empty() && !hasClockingSkew && primitiveDelays.empty()) {
    for (auto relation : design.getOps<SimVPIRelationDeclOp>())
      if (get<metadata::VpiExpressionIdentifier>(relation)) {
        auto reference = relation.getSource();
        auto source =
            reference.getKind() == VPIObjectRefKind::Symbol
                ? referenceSymbols
                      .lookupNearestSymbolFrom<SimVPIExpressionDeclOp>(
                          relation, reference.getSymbol())
                : SimVPIExpressionDeclOp{};
        if (!source || !source.getDefinitionAttr())
          return relation.emitOpError(
              "expression identifier requires a computed source");
      }
    return success();
  }
  Builder builder(design.getContext());
  DenseMap<Attribute, size_t> sequenceFormalCounts;
  DenseMap<Attribute, size_t> functionFormalCounts;
  for (auto relation : design.getOps<SimVPIRelationDeclOp>())
    if (relation.getSelector() == uint32_t(Kind::IODecl) &&
        relation.getMode() == VPIRelationMode::Iterate)
      ++functionFormalCounts[relation.getSourceAttr()];
  for (auto anchor : design.getOps<SimVPIObjectAnchorOp>())
    if (anchor.getVpiKind() == uint32_t(Kind::SeqFormalDecl))
      ++sequenceFormalCounts[anchor.getParentAttr()];
  DenseMap<Attribute, Endpoint> endpoints;
  DenseMap<uint64_t, SimScopeDeclOp> scopes;
  DenseSet<uint64_t> ids;
  auto numeric = [&](VPIObjectRefKind kind, IntegerAttr id) {
    return VPIObjectRefAttr::get(design.getContext(), kind, id);
  };
  auto symbolic = [&](StringAttr name) {
    return VPIObjectRefAttr::get(design.getContext(),
                                 FlatSymbolRefAttr::get(name));
  };
  for (Operation &operation : design.getBody().front()) {
    if (auto scope = dyn_cast<SimScopeDeclOp>(operation))
      scopes[scope.getId()] = scope;
    else if (auto statement = dyn_cast<SimStatementDeclOp>(operation))
      endpoints[numeric(VPIObjectRefKind::Statement, statement.getIdAttr())] = {
          statement, statement.getVpiKind(), statement.getScopeId()};
    else if (auto call = dyn_cast<SimVPICallDeclOp>(operation))
      endpoints[symbolic(call.getSymNameAttr())] = {
          call, call.getVpiKind(), call.getScopeId(),
          call.getType().value_or(Type{}), call.getVpiTypeAttr()};
    else if (auto port = dyn_cast<SimPortDeclOp>(operation))
      endpoints[numeric(VPIObjectRefKind::Port, port.getIdAttr())] = {
          port, uint32_t(Kind::Port), port.getScopeId(), port.getType(),
          port.getVpiTypeAttr()};
    else if (auto storage = dyn_cast<SimStorageDeclOp>(operation))
      endpoints[numeric(VPIObjectRefKind::Storage, storage.getIdAttr())] = {
          storage, vpiKindForStorage(storage.getVpiTypeAttr()),
          storage.getScopeId(), storage.getType(), storage.getVpiTypeAttr()};
    else if (auto net = dyn_cast<SimNetDeclOp>(operation))
      endpoints[numeric(VPIObjectRefKind::Net, net.getIdAttr())] = {
          net, vpiKindForNet(net.getVpiTypeAttr()), net.getScopeId(),
          net.getType(), net.getVpiTypeAttr()};
    else if (auto net = dyn_cast<SimVPINetIdentityDeclOp>(operation))
      endpoints[numeric(VPIObjectRefKind::NetIdentity, net.getIdAttr())] = {
          net, vpiKindForNet(net.getVpiType()), net.getScopeId(), net.getType(),
          net.getVpiType()};
    else if (auto anchor = dyn_cast<SimVPIObjectAnchorOp>(operation)) {
      auto frozen = anchor.getImmutableValueAttr();
      endpoints[symbolic(anchor.getSymNameAttr())] = {
          anchor,
          anchor.getVpiKind(),
          anchor.getEnclosingScopeId(),
          frozen ? frozen.getType() : Type{},
          anchor.getVpiTypeAttr(),
          frozen};
    } else if (auto local = dyn_cast<SimVPILocalDeclOp>(operation))
      endpoints[symbolic(local.getSymNameAttr())] = {
          local, vpiKindForClassMember(local.getVpiType()), local.getScopeId(),
          local.getValueType(), local.getVpiType()};
    else if (auto expression = dyn_cast<SimVPIExpressionDeclOp>(operation)) {
      if (expression.getDefinitionAttr())
        continue;
      if (!ids.insert(expression.getId()).second)
        return expression.emitOpError("duplicates an expression occurrence ID");
      endpoints[symbolic(expression.getSymNameAttr())] = {
          expression,
          expression.getVpiKind(),
          *expression.getScopeId(),
          expression.getType().value_or(Type{}),
          expression.getVpiTypeAttr(),
          expression.getImmutableValueAttr()};
    }
  }
  auto borrowedLeafType = [&](const Endpoint &target) -> VPITypeSemanticsAttr {
    if (target.semantic)
      return target.semantic;
    auto anchor = dyn_cast_if_present<SimVPIObjectAnchorOp>(target.operation);
    auto backing = anchor ? anchor.getBackingAttr() : VPIObjectBackingAttr{};
    if (!backing || (backing.getKind() != VPIObjectBackingKind::Storage &&
                     backing.getKind() != VPIObjectBackingKind::Net))
      return {};
    auto physical = endpoints.find(
        numeric(backing.getKind() == VPIObjectBackingKind::Storage
                    ? VPIObjectRefKind::Storage
                    : VPIObjectRefKind::Net,
                backing.getId()));
    return physical == endpoints.end() ? VPITypeSemanticsAttr{}
                                       : physical->second.semantic;
  };
  // Definition members retain their shared declaration and exact instance
  // specialization. Never substitute the source default for the effective
  // parameter value or allocate a duplicate per-instance declaration.
  SymbolTableCollection symbols;
  // By specialization and member; the first in design order applies.
  std::optional<DenseMap<std::pair<Attribute, Attribute>,
                         SimVPIDefinitionMemberSpecializationOp>>
      specializations;
  auto registerMember = [&](Operation *use,
                            VPIObjectRefAttr reference) -> LogicalResult {
    if (!reference ||
        reference.getKind() != VPIObjectRefKind::DefinitionMember ||
        endpoints.contains(reference))
      return success();
    if (failed(verifyVPIDefinitionMemberRef(use, design, reference, symbols)))
      return failure();
    auto member = symbols.lookupSymbolIn<SimVPIDefinitionMemberDeclOp>(
        design, reference.getSymbol());
    auto scope = scopes.lookup(reference.getId().getValue().getZExtValue());
    if (!specializations) {
      specializations.emplace();
      for (auto specialization :
           design.getOps<SimVPIDefinitionMemberSpecializationOp>())
        specializations->try_emplace({specialization.getSpecializationAttr(),
                                      specialization.getMemberAttr()},
                                     specialization);
    }
    auto specialization = specializations->lookup(
        {scope.getVpiSpecializationAttr(), reference.getSymbol()});
    if (!specialization)
      return use->emitOpError(
          "expression member requires its exact effective specialization");
    endpoints[reference] = {
        member,
        member.getVpiKind(),
        scope.getId(),
        Type{},
        specialization.getEffectiveType(),
        specialization->getAttrOfType<FrozenConstantAttr>("immutable_value")};
    return success();
  };
  for (auto relation : design.getOps<SimVPIRelationDeclOp>())
    if (failed(registerMember(relation, relation.getSource())) ||
        failed(registerMember(relation, relation.getTarget())))
      return failure();
  for (auto expression : expressions)
    if (failed(registerMember(expression, expression.getMatchedSubjectAttr())))
      return failure();
  using Slot = std::tuple<const void *, uint32_t, uint32_t, uint64_t>;
  std::map<Slot, SmallVector<SimVPIRelationDeclOp>> relations;
  DenseMap<Attribute, SmallVector<SimVPIRelationDeclOp>> outgoing, incoming;
  for (auto relation : design.getOps<SimVPIRelationDeclOp>()) {
    if (auto name = get<metadata::VpiExpressionIdentifier>(relation)) {
      auto source = endpoints.find(relation.getSource());
      auto target = endpoints.find(relation.getTarget());
      auto definitionSource =
          source == endpoints.end() &&
                  relation.getSource().getKind() == VPIObjectRefKind::Symbol
              ? referenceSymbols
                    .lookupNearestSymbolFrom<SimVPIExpressionDeclOp>(
                        relation, relation.getSource().getSymbol())
              : SimVPIExpressionDeclOp{};
      if (definitionSource && definitionSource.getDefinitionAttr()) {
        auto member =
            referenceSymbols
                .lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
                    relation, relation.getTarget().getSymbol());
        if (!member || name != member.getMemberNameAttr())
          return relation.emitOpError(
              "default identifier must match its exact declaration name");
        continue;
      }
      bool callSpelling = source != endpoints.end() &&
                          source->second.kind == uint32_t(Kind::FuncCall) &&
                          relation.getSelector() == uint32_t(Kind::Function);
      if (name.empty() ||
          llvm::any_of(name.getValue(),
                       [callSpelling](unsigned char byte) {
                         return byte < 32 || (!callSpelling && byte == 32) ||
                                byte == 127;
                       }) ||
          source == endpoints.end() || target == endpoints.end() ||
          !isa<SimVPIExpressionDeclOp>(source->second.operation) ||
          isa<SimVPIExpressionDeclOp>(target->second.operation))
        return relation.emitOpError("expression identifier requires a raw "
                                    "nonempty declaration-leaf name");
    }
    relations[{relation.getSource().getAsOpaquePointer(),
               relation.getSelector(), uint32_t(relation.getMode()),
               relation.getOrdinal()}]
        .push_back(relation);
    outgoing[relation.getSource()].push_back(relation);
    incoming[relation.getTarget()].push_back(relation);
  }
  if (!primitiveDelays.empty()) {
    struct ArityProof {
      uint64_t members = 0;
      uint64_t typedMembers = 0;
      unsigned limit = 3;
    };
    DenseMap<FlatSymbolRefAttr, ArityProof> proofs;
    for (auto [relation, anchor] : primitiveDelays)
      proofs.try_emplace(FlatSymbolRefAttr::get(anchor.getSymNameAttr()));
    auto updateProofs = [&](SimVPIObjectAnchorOp anchor, auto update) {
      auto updateOwner = [&](FlatSymbolRefAttr owner) {
        auto entry = proofs.find(owner);
        if (entry != proofs.end())
          update(entry->second);
      };
      updateOwner(FlatSymbolRefAttr::get(anchor.getSymNameAttr()));
      if (anchor.getParentAttr() && anchor.getMemberIndices())
        updateOwner(anchor.getParentAttr());
    };
    auto inlineSubtype =
        [](SimVPIObjectAnchorOp anchor) -> std::optional<uint32_t> {
      if (auto properties =
              anchor->getAttrOfType<VPIPropertySetAttr>("vpi_properties"))
        for (auto property :
             properties.getProperties().getAsRange<VPIPropertyAttr>())
          if (property.getSelector().getInt() == 33)
            if (auto value = dyn_cast<IntegerAttr>(property.getValue()))
              return value.getUInt();
      return {};
    };
    auto retainArity = [](ArityProof &proof, unsigned limit) {
      ++proof.typedMembers;
      proof.limit = std::min(proof.limit, limit);
    };
    auto retainBuiltinSubtype = [&](ArityProof &proof, uint32_t kind,
                                    uint32_t subtype) {
      const auto *primitive = reflection::findVPIBuiltinPrimitive(subtype);
      if (primitive && primitive->objectKind == kind)
        retainArity(proof, reflection::vpiPrimitiveDelayMaxArity(kind, subtype));
    };
    for (auto anchor : design.getOps<SimVPIObjectAnchorOp>()) {
      uint32_t kind = anchor.getVpiKind();
      if (!reflection::vpiObjectSetContains(
              reflection::VPIObjectSetID::PrimitiveConcreteObjects, kind))
        continue;
      updateProofs(anchor, [&](ArityProof &proof) {
        ++proof.members;
        if (kind == uint32_t(Kind::Udp))
          // UDP delay2 is independent of the definition's kind (IEEE 1800-2023 29.8).
          retainArity(proof, reflection::vpiPrimitiveDelayMaxArity(kind));
        else if (auto subtype = inlineSubtype(anchor))
          retainBuiltinSubtype(proof, kind, *subtype);
      });
    }
    for (auto binding : design.getOps<SimVPIDefinitionBindingOp>()) {
      auto anchor = symbols.lookupSymbolIn<SimVPIObjectAnchorOp>(
          design, binding.getSourceAttr());
      if (!anchor)
        continue;
      updateProofs(anchor, [&](ArityProof &proof) {
        if (inlineSubtype(anchor))
          return;
        auto definition = symbols.lookupSymbolIn<SimVPIDefinitionDeclOp>(
            design, binding.getDefinitionAttr());
        if (definition && definition.getPrimitiveType())
          retainBuiltinSubtype(proof, anchor.getVpiKind(),
                               *definition.getPrimitiveType());
      });
    }
    for (auto [relation, anchor] : primitiveDelays) {
      unsigned arity = 1;
      if (auto target = endpoints.find(relation.getTarget());
          target != endpoints.end())
        if (auto expression =
                dyn_cast<SimVPIExpressionDeclOp>(target->second.operation);
            expression &&
            expression.getOpType() == reflection::vpiPathDelayListOperation)
          arity = llvm::count_if(outgoing[relation.getTarget()], [](auto edge) {
            return edge.getSelector() == uint32_t(Relation::OperandRel);
          });
      const auto &proof =
          proofs.find(FlatSymbolRefAttr::get(anchor.getSymNameAttr()))->second;
      if (!proof.members || proof.typedMembers != proof.members ||
          arity > proof.limit)
        return relation.emitOpError("invalid primitive subtype delay arity");
    }
  }
  // Resolve only immutable arithmetic. This walk precedes the complete
  // ownership proof, so it checks cycles, exact operand ordering, arity and
  // effective type context before invoking the pure evaluator.
  auto zeroReplication = [](const Endpoint &operand) {
    auto expression =
        dyn_cast_if_present<SimVPIExpressionDeclOp>(operand.operation);
    return expression && expression.getSourceOnly() &&
           reflection::isVPIZeroReplication(
               expression.getVpiKind(), expression.getOpType().value_or(0),
               expression.getSourceFlags().value_or(0));
  };
  auto evaluateInteger =
      [&](const Endpoint &requested) -> std::optional<VPIConstantValue> {
    DenseMap<Operation *, std::optional<VPIConstantValue>> values;
    DenseSet<Operation *> visiting;
    SmallVector<std::pair<const Endpoint *, bool>> pending{{&requested, false}};
    auto operandsFor = [&](const Endpoint &node)
        -> std::optional<SmallVector<const Endpoint *, 3>> {
      auto expression =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(node.operation);
      bool zero = zeroReplication(node);
      if (!expression || (expression.getSourceOnly() && !zero) ||
          node.kind != uint32_t(Kind::Operation) || !expression.getOpType())
        return std::nullopt;
      auto descriptor =
          reflection::findVPISourceOperator(*expression.getOpType());
      bool concatenation = *expression.getOpType() == concatOp ||
                           *expression.getOpType() == multiConcatOp;
      if (!concatenation &&
          (!descriptor || reflection::integralOperatorRule(descriptor->value) ==
                              reflection::VPIIntegralOperatorRule::Unsupported))
        return std::nullopt;
      auto &relations = outgoing[symbolic(expression.getSymNameAttr())];
      size_t count =
          concatenation
              ? llvm::count_if(relations,
                               [](auto relation) {
                                 return relation.getSelector() ==
                                        uint32_t(Relation::OperandRel);
                               })
              : descriptor->arity;
      if (concatenation &&
          count < (*expression.getOpType() == multiConcatOp ? 2u : 1u))
        return std::nullopt;
      SmallVector<const Endpoint *, 3> result(count, nullptr);
      bool minTypMax =
          expression.getOpType() == reflection::vpiMinTypMaxOperation;
      for (auto relation : relations) {
        if (!reflection::isVPIExpressionChildRelation(relation.getSelector()))
          continue;
        if (relation.getSelector() != uint32_t(Relation::OperandRel) ||
            relation.getMode() != VPIRelationMode::Iterate ||
            relation.getOrdinal() >= result.size() ||
            result[relation.getOrdinal()])
          return std::nullopt;
        auto found = endpoints.find(relation.getTarget());
        if (found == endpoints.end())
          return std::nullopt;
        if (zeroReplication(found->second)) {
          if (!reflection::isVPIConcatenationDataOperand(
                  node.kind, *expression.getOpType(), relation.getOrdinal()))
            return std::nullopt;
        } else if ((!(minTypMax && isFloating(found->second.semantic)) &&
                    (!isIntegral(found->second.semantic) ||
                     !found->second.width)))
          return std::nullopt;
        result[relation.getOrdinal()] = &found->second;
      }
      if (llvm::is_contained(result, nullptr))
        return std::nullopt;
      return result;
    };
    auto valueFor =
        [&](const Endpoint &node) -> std::optional<VPIConstantValue> {
      if (auto leaf = constantLeaf(node))
        return leaf;
      return values.lookup(node.operation);
    };
    while (!pending.empty()) {
      auto [node, ready] = pending.pop_back_val();
      if (constantLeaf(*node) || values.contains(node->operation))
        continue;
      auto operands = operandsFor(*node);
      bool zero = zeroReplication(*node);
      if (!operands || (!zero && !isIntegral(node->semantic)))
        return std::nullopt;
      auto expression = cast<SimVPIExpressionDeclOp>(node->operation);
      auto active = ArrayRef(*operands);
      bool minTypMax =
          expression.getOpType() == reflection::vpiMinTypMaxOperation;
      if (minTypMax) {
        uint32_t selected = reflection::vpiMinTypMaxOperand(
            expression.getSourceFlags().value_or(0));
        if (selected >= active.size())
          return std::nullopt;
        active = active.slice(selected, 1);
      }
      if (!ready) {
        if (!visiting.insert(node->operation).second)
          return std::nullopt;
        pending.push_back({node, true});
        for (auto *operand : active)
          pending.push_back({operand, false});
        continue;
      }
      SmallVector<VPIConstantValue, 3> inputs;
      SmallVector<reflection::VPIIntegralExpressionShape, 3> shapes;
      for (auto *operand : active) {
        auto value = valueFor(*operand);
        if (!value)
          return std::nullopt;
        inputs.push_back(std::move(*value));
        auto child =
            dyn_cast_if_present<SimVPIExpressionDeclOp>(operand->operation);
        shapes.push_back(
            {operand->width,
             operand->semantic && operand->semantic.getIsSigned(),
             operand->semantic && operand->semantic.getIsFourState(),
             child ? uint32_t(child.getOpType().value_or(0)) : 0});
      }
      values[node->operation] =
          minTypMax ? std::optional(resizeVPIConstant(
                          inputs.front(), node->width, shapes.front().isSigned,
                          node->semantic.getIsFourState()))
                    : evaluateVPIIntegralConstant(
                          *expression.getOpType(),
                          {node->width, !zero && node->semantic.getIsSigned(),
                           !zero && node->semantic.getIsFourState()},
                          inputs, shapes);
      visiting.erase(node->operation);
    }
    return valueFor(requested);
  };
  auto knownInteger = [&](const Endpoint &requested) -> std::optional<int64_t> {
    auto value = evaluateInteger(requested);
    return value && requested.semantic
               ? knownVPIConstantInteger(*value,
                                         requested.semantic.getIsSigned())
               : std::nullopt;
  };
  // A skew may be a parameter (IEEE 1800-2023 14.4), also a real one.
  auto realParameterValue = [](const Endpoint &endpoint) {
    bool parameter = endpoint.kind == uint32_t(Kind::Parameter) ||
                     endpoint.kind == uint32_t(Kind::SpecParam);
    return parameter && endpoint.frozen
               ? dyn_cast<FloatAttr>(endpoint.frozen.getValue())
               : FloatAttr{};
  };
  auto validClockingDelay = [&](const Endpoint &requested) {
    if (auto value = realParameterValue(requested))
      return value.getValue().isFinite() &&
             (value.getValue().isZero() || !value.getValue().isNegative());
    if (auto literal = constantLeaf(requested))
      return literal->unknown.isZero() &&
             !(requested.semantic && requested.semantic.getIsSigned() &&
               literal->value.isNegative());
    auto root =
        dyn_cast_if_present<SimVPIExpressionDeclOp>(requested.operation);
    if (auto value = floatingLiteralValue(root))
      return value.getValue().isFinite();
    if (root && root.getVpiKind() == uint32_t(Kind::Constant) &&
        root.getSourceFlags() == reflection::expressionOneStep)
      return true;
    SmallVector<const Endpoint *> pending{&requested};
    DenseSet<Operation *> seen;
    while (!pending.empty()) {
      const Endpoint *node = pending.pop_back_val();
      if (constantLeaf(*node))
        continue;
      auto computed =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(node->operation);
      auto value = floatingLiteralValue(computed);
      if (!value)
        value = realParameterValue(*node);
      if (value) {
        if (!value.getValue().isFinite())
          return false;
        continue;
      }
      if (!computed || computed.getSourceOnly() || isRealArithmetic(computed) ||
          !seen.insert(computed).second)
        return false;
      auto children = outgoing.find(symbolic(computed.getSymNameAttr()));
      if (children == outgoing.end())
        return false;
      for (auto edge : children->second) {
        if (!reflection::isVPIComputedChildRelation(node->kind,
                                                    edge.getSelector()))
          continue;
        if (computed.getOpType() == reflection::vpiMinTypMaxOperation &&
            edge.getOrdinal() != reflection::vpiMinTypMaxOperand(
                                     computed.getSourceFlags().value_or(0)))
          continue;
        auto target = endpoints.find(edge.getTarget());
        if (target == endpoints.end())
          return false;
        pending.push_back(&target->second);
      }
    }
    if (isFloating(requested.semantic))
      return true;
    auto value = evaluateInteger(requested);
    return !value ||
           (value->unknown.isZero() &&
            !(requested.semantic && requested.semantic.getIsSigned() &&
              value->value.isNegative()));
  };
  if (hasClockingSkew)
    for (auto relation : design.getOps<SimVPIRelationDeclOp>()) {
      if (relation.getSelector() != uint32_t(Relation::OutputSkewRel))
        continue;
      auto owner = endpoints.find(relation.getSource());
      if (owner == endpoints.end() ||
          owner->second.kind != uint32_t(Kind::ClockingIODecl))
        continue;
      auto value = endpoints.find(relation.getTarget());
      if (value == endpoints.end() || !validClockingDelay(value->second))
        return relation.emitOpError(
            "clocking skew requires a nonnegative constant expression");
    }
  auto lexicalAssertion = [&](Operation *current,
                              bool bodyOnly = false) -> SimVPIObjectAnchorOp {
    for (size_t depth = 0; current && depth != endpoints.size(); ++depth) {
      VPIObjectRefAttr owner;
      auto expression = dyn_cast<SimVPIExpressionDeclOp>(current);
      if (expression) {
        owner = expression.getOwner();
      } else if (auto anchor = dyn_cast<SimVPIObjectAnchorOp>(current)) {
        if (anchor.getVpiKind() == uint32_t(Kind::SequenceDecl) ||
            anchor.getVpiKind() == uint32_t(Kind::PropertyDecl))
          return anchor;
        if (auto parent = anchor.getParentAttr())
          owner = VPIObjectRefAttr::get(design.getContext(), parent);
      }
      auto next = owner ? endpoints.find(owner) : endpoints.end();
      if (bodyOnly && expression && next != endpoints.end() &&
          isa_and_nonnull<SimVPIObjectAnchorOp>(next->second.operation) &&
          !reflection::isVPIAssertionBodySlot(
              next->second.kind, expression.getSelector(),
              expression.getMode() == VPIRelationMode::Iterate))
        return {};
      current = next == endpoints.end() ? nullptr : next->second.operation;
    }
    return {};
  };
  auto isBoundFormal = [](const Endpoint &endpoint) {
    if (!reflection::isVPIAssertionFormal(endpoint.kind))
      return false;
    auto formal = dyn_cast_if_present<SimVPIObjectAnchorOp>(endpoint.operation);
    if (!formal)
      return false;
    auto type = endpoint.semantic;
    if (type && type.getKind() != VPITypeKind::ShortInt &&
        type.getKind() != VPITypeKind::Int &&
        type.getKind() != VPITypeKind::LongInt)
      return false;
    auto properties =
        formal->getAttrOfType<VPIPropertySetAttr>("vpi_properties");
    return properties &&
           llvm::any_of(properties.getProperties(), [](Attribute attribute) {
             auto property = cast<VPIPropertyAttr>(attribute);
             auto value = dyn_cast<IntegerAttr>(property.getValue());
             return property.getSelector().getInt() == 20 && value &&
                    value.getInt() == 5; // vpiNoDirection
           });
  };
  // Memoize the declaration/default at the root of each unbound let
  // expression. Operand leaves are checked against its exact formal scope.
  DenseMap<Operation *, SimVPIObjectAnchorOp> letTemplateOwners;
  auto letTemplateOwner = [&](SimVPIExpressionDeclOp expression) {
    SmallVector<Operation *> path;
    auto current = expression;
    SimVPIObjectAnchorOp owner;
    while (current && path.size() < expressions.size()) {
      auto known = letTemplateOwners.find(current);
      if (known != letTemplateOwners.end()) {
        owner = known->second;
        break;
      }
      if (current.getSourceFlags() != reflection::expressionLetTemplate)
        break;
      path.push_back(current);
      auto parent = endpoints.find(current.getOwner());
      if (parent == endpoints.end())
        break;
      owner =
          dyn_cast_if_present<SimVPIObjectAnchorOp>(parent->second.operation);
      if (owner)
        break;
      current =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(parent->second.operation);
    }
    for (Operation *member : path)
      letTemplateOwners.try_emplace(member, owner);
    return owner;
  };
  DenseMap<Attribute, Attribute> parents;
  DenseSet<Operation *> usedMatchCalls;
  for (auto expression : expressions) {
    auto self = symbolic(expression.getSymNameAttr());
    auto owner = endpoints.find(expression.getOwner());
    if (owner == endpoints.end() || !scopes.count(*expression.getScopeId()))
      return expression.emitOpError("requires exact retained owner and scope");
    bool ownerExpression = isa<SimVPIExpressionDeclOp>(owner->second.operation);
    if (get<metadata::VpiEnumTypespec>(expression)) {
      auto parent =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(owner->second.operation);
      if (!parent ||
          (parent.getSourceFlags() != reflection::expressionLexicalBound &&
           !(reflection::isVPILexicalFunctionCall(parent.getVpiKind()) &&
             expression.getSelector() == uint32_t(Relation::ArgumentRel))))
        return expression.emitOpError(
            "enum constant requires a lexical bound operand");
    }
    bool zero = reflection::isVPIZeroReplication(
        expression.getVpiKind(), expression.getOpType().value_or(0),
        expression.getSourceFlags().value_or(0));
    if (zero) {
      auto concat =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(owner->second.operation);
      if (!concat ||
          (concat.getSourceOnly() &&
           !reflection::isVPIZeroReplication(
               concat.getVpiKind(), concat.getOpType().value_or(0),
               concat.getSourceFlags().value_or(0))) ||
          expression.getSelector() != uint32_t(Relation::OperandRel) ||
          expression.getMode() != VPIRelationMode::Iterate ||
          !reflection::isVPIConcatenationDataOperand(
              concat.getVpiKind(), concat.getOpType().value_or(0),
              expression.getOrdinal()))
        return expression.emitOpError(
            "zero replication requires an enclosing concatenation");
    }
    if (expression.getVpiKind() == uint32_t(Kind::ClockingBlock) &&
        (!ownerExpression || owner->second.kind != uint32_t(Kind::NamedEvent) ||
         expression.getSelector() != uint32_t(Relation::PrefixRel)))
      return expression.emitOpError(
          "clocking block reference requires its exact event occurrence");
    bool ownerStatement = isa<SimStatementDeclOp>(owner->second.operation);
    bool ownerPort = owner->second.kind == uint32_t(Kind::Port);
    bool ownerTerminal = owner->second.kind == uint32_t(Kind::PrimTerm);
    auto callOwner = dyn_cast<SimVPICallDeclOp>(owner->second.operation);
    bool callArgument =
        callOwner &&
        (owner->second.kind == uint32_t(Kind::FuncCall) ||
         owner->second.kind == uint32_t(Kind::TaskCall) ||
         callOwner.getUserTaskSlotAttr()) &&
        expression.getSelector() == uint32_t(Relation::ArgumentRel);
    bool propertyArgument =
        isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
        owner->second.kind == uint32_t(Kind::PropertyInst) &&
        expression.getSelector() == uint32_t(Relation::ArgumentRel);
    bool defparamRhs = isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
                       owner->second.kind == uint32_t(Kind::DefParam) &&
                       expression.getSelector() == uint32_t(Relation::RhsRel);
    bool declarationExpression =
        expression.getSelector() == uint32_t(Relation::ExprRel) &&
        (isa<SimStorageDeclOp>(owner->second.operation) ||
         (isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
          (reflection::isVPIAssertionFormal(owner->second.kind) ||
           owner->second.kind == uint32_t(Kind::SequenceDecl) ||
           owner->second.kind == uint32_t(Kind::LetDecl) ||
           owner->second.kind == uint32_t(Kind::IODecl) ||
           owner->second.kind == uint32_t(Kind::ClockingIODecl) ||
           owner->second.kind == uint32_t(Kind::PathTerm))));
    bool pathCondition =
        isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
        owner->second.kind == uint32_t(Kind::ModPath) &&
        expression.getSelector() == uint32_t(Relation::ConditionRel);
    bool pathDelay = isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
                     owner->second.kind == uint32_t(Kind::ModPath) &&
                     expression.getSelector() == uint32_t(Relation::DelayRel);
    bool primitiveDelay =
        isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
        expression.getSelector() == uint32_t(Relation::DelayRel) &&
        reflection::isVPIPrimitiveDelayOwner(owner->second.kind);
    bool timingCheckDelay =
        owner->second.kind == uint32_t(Kind::Tchk) &&
        expression.getSelector() == uint32_t(Relation::DelayRel);
    bool timingCheckArgument =
        owner->second.kind == uint32_t(Kind::Tchk) &&
        expression.getSelector() == uint32_t(Relation::ExprRel);
    bool timingCheckEvent =
        owner->second.kind == uint32_t(Kind::TchkTerm) &&
        (expression.getSelector() == uint32_t(Relation::ExprRel) ||
         expression.getSelector() == uint32_t(Relation::ConditionRel));
    if (expression.getOpType() == reflection::vpiPathDelayListOperation &&
        !pathDelay && !timingCheckDelay && !primitiveDelay)
      return expression.emitOpError("delay list must be owned by its module "
                                    "path, timing check, or primitive");
    bool caseLabel = owner->second.kind == uint32_t(Kind::CaseItem) &&
                     expression.getSelector() == uint32_t(Relation::ExprRel);
    if (!ownerExpression && expression.getMode() != VPIRelationMode::Handle &&
        !caseLabel && !callArgument && !propertyArgument &&
        !timingCheckArgument)
      return expression.emitOpError(
          "compact root requires a singular, case-label or argument slot");
    bool assertionClock =
        isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
        reflection::vpiObjectSetContains(
            reflection::VPIObjectSetID::ConcurrentAssertionObjects,
            owner->second.kind) &&
        expression.getSelector() == uint32_t(Relation::ClockingEventRel);
    bool clockingEvent =
        isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
        owner->second.kind == uint32_t(Kind::ClockingBlock) &&
        expression.getSelector() == uint32_t(Relation::ClockingEventRel);
    bool clockingSkew = isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
                        reflection::isVPIClockingSkewSlot(
                            owner->second.kind, expression.getSelector());
    bool proceduralDelay =
        ownerStatement && owner->second.kind == uint32_t(Kind::DelayControl) &&
        expression.getSelector() == uint32_t(Relation::DelayRel);
    if (expression.getVpiKind() == uint32_t(Kind::DelayControl) &&
        (!clockingSkew || !reflection::vpiSkewUsesDelayControl(
                              owner->second.kind, expression.getSelector())))
      return expression.emitOpError(
          "declarative delay requires a clocking skew owner");
    if (expression.getVpiKind() == uint32_t(Kind::Constant) &&
        expression.getSourceFlags() == reflection::expressionOneStep &&
        !clockingSkew && !proceduralDelay &&
        (!ownerExpression ||
         owner->second.kind != uint32_t(Kind::DelayControl)))
      return expression.emitOpError(
          "one-step constant requires a clocking skew or procedural delay");
    if (expression.getVpiKind() == uint32_t(Kind::EventControl) &&
        !clockingEvent)
      return expression.emitOpError(
          "declarative event control requires a clocking block owner");
    bool propertyExpression =
        isa<SimVPIObjectAnchorOp>(owner->second.operation) &&
        ((owner->second.kind == uint32_t(Kind::PropertySpec) &&
          (expression.getSelector() == uint32_t(Relation::ClockingEventRel) ||
           expression.getSelector() == uint32_t(Kind::PropertyExpr))) ||
         ((owner->second.kind == uint32_t(Kind::PropertySpec) ||
           owner->second.kind == uint32_t(Kind::PropertyInst)) &&
          expression.getSelector() == uint32_t(Relation::DisableConditionRel)));
    if (!ownerExpression && !ownerStatement && !ownerPort && !ownerTerminal &&
        !callArgument && !assertionClock && !clockingEvent && !clockingSkew &&
        !propertyExpression && !propertyArgument && !declarationExpression &&
        !pathCondition && !pathDelay && !timingCheckDelay && !primitiveDelay &&
        !timingCheckArgument && !timingCheckEvent && !defparamRhs)
      return expression.emitOpError("owner must be an expression, statement, "
                                    "port, terminal, ordinary call, "
                                    "assertion clock, property, or declaration");
    uint64_t scope = owner->second.scope;
    if (ownerPort &&
        expression.getSelector() == uint32_t(Relation::HighConnRel)) {
      auto instance = scopes.lookup(scope);
      if (!instance || !instance.getParent())
        return expression.emitOpError(
            "higher connection requires an instantiating scope");
      scope = *instance.getParent();
    }
    if (scope != *expression.getScopeId())
      return expression.emitOpError(
          "expression scope disagrees with its source occurrence");
    bool privateSubject = expression.getSelector() == 0;
    bool formalProjection =
        expression.getMatchedSubjectAttr() &&
        reflection::isVPIAssertionFormal(expression.getVpiKind());
    bool iterate = expression.getMode() == VPIRelationMode::Iterate;
    const auto *edge = reflection::findVPITraversal(
        owner->second.kind, expression.getSelector(),
        iterate ? reflection::VPITraversalMode::Iterate
                : reflection::VPITraversalMode::Handle);
    bool formalMatchItem = false;
    if (reflection::isVPIFormalMatchItemSlot(owner->second.kind,
                                             expression.getSelector(), iterate,
                                             expression.getVpiKind()))
      if (auto projection = dyn_cast_if_present<SimVPIExpressionDeclOp>(
              owner->second.operation))
        formalMatchItem = bool(projection.getMatchedSubjectAttr());
    bool formalProjectionSlot = false;
    if (formalProjection) {
      auto parent =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(owner->second.operation);
      formalProjectionSlot = reflection::isVPIFormalMatchProjectionSlot(
          owner->second.kind, expression.getSelector(), iterate,
          expression.getVpiKind(), parent ? parent.getOpType().value_or(0) : 0,
          parent ? parent.getSourceFlags().value_or(0) : 0,
          expression.getOrdinal());
    }
    // An io decl of a modport has no definition binding that would give its
    // expression, so it owns one, such as the bit of .k(bus[3]) (37.7, 37.13).
    auto ownerAnchor =
        dyn_cast_if_present<SimVPIObjectAnchorOp>(owner->second.operation);
    bool staticMemberExpression =
        ownerAnchor && !ownerAnchor.getBackingAttr() && edge &&
        edge->automaticRelation ==
            reflection::VPIAutomaticRelation::DefinitionMemberExpr;
    if (!privateSubject && !formalMatchItem &&
        (!edge || edge->statementContainment ||
         (edge->automaticRelation != reflection::VPIAutomaticRelation::None &&
          !staticMemberExpression) ||
         !(reflection::vpiObjectSetContains(edge->targets,
                                            expression.getVpiKind()) ||
           formalProjectionSlot)))
      return expression.emitOpError(
          "owner relation is not a legal expression slot");
    auto &slot = relations[{
        expression.getOwner().getAsOpaquePointer(), expression.getSelector(),
        uint32_t(expression.getMode()), expression.getOrdinal()}];
    SimVPIRelationDeclOp exactOwner;
    if (privateSubject) {
      auto projection =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(owner->second.operation);
      if (!projection || projection.getMatchedSubjectAttr() != self ||
          expression.getMode() != VPIRelationMode::Handle)
        return expression.emitOpError(
            "requires the matching private subject owner");
      if (llvm::any_of(outgoing[self], [](auto relation) {
            return relation.getSelector() == uint32_t(Kind::Attribute);
          }))
        return expression.emitOpError(
            "match subject attributes require the public projection");
    } else {
      if (slot.size() != 1 || slot[0].getTarget() != self)
        return expression.emitOpError(
            "requires one matching exact owner relation");
      exactOwner = slot[0];
    }
    for (auto relation : incoming[self])
      if (relation != exactOwner &&
          !(relation.getSelector() == uint32_t(Relation::ParentRel) &&
            relation.getMode() == VPIRelationMode::Handle &&
            endpoints.contains(relation.getSource()) &&
            endpoints.lookup(relation.getSource()).kind ==
                uint32_t(Kind::Attribute)) &&
          !(relation.getSelector() == uint32_t(Relation::UseRel) &&
            relation.getMode() == VPIRelationMode::Iterate))
        return expression.emitOpError(
            "computed occurrence cannot have multiple owners");
    parents[self] =
        ownerExpression ? Attribute(expression.getOwner()) : Attribute{};

    bool letTemplate =
        expression.getSourceFlags() == reflection::expressionLetTemplate;
    bool lexicalCall =
        reflection::isVPILexicalFunctionCall(expression.getVpiKind());
    auto systemCall =
        expression->getAttrOfType<StringAttr>("lexical_system_call");
    bool typeQuery = systemCall && reflection::lexicalSystemFunction(
                                       systemCall.getValue()) == "$bits";
    bool liveTime = systemCall &&
                    reflection::vpiTimeQuery(systemCall.getValue()) !=
                        reflection::VPITimeQuery::None;
    bool lexicalBound = (lexicalCall && !liveTime) ||
                        expression.getSourceFlags() ==
                            reflection::expressionLexicalBound;
    if (lexicalBound) {
      auto parent =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(owner->second.operation);
      auto flags = parent ? parent.getSourceFlags().value_or(0) : 0;
      bool callArgument =
          parent && reflection::isVPILexicalFunctionCall(parent.getVpiKind()) &&
          expression.getSelector() == uint32_t(Relation::ArgumentRel);
      bool boundOperand =
          parent &&
          expression.getSelector() == uint32_t(Relation::OperandRel) &&
          (flags == reflection::expressionLexicalBound ||
           ((flags & reflection::expressionTemporal) &&
            expression.getOrdinal() >= reflection::firstVPITemporalBound(
                                           parent.getOpType().value_or(0))));
      if (!callArgument && !boundOperand)
        return expression.emitOpError(
            "lexical expression must occupy a temporal bound slot");
    }
    SimVPIObjectAnchorOp templateRoot, letDeclaration;
    if (letTemplate) {
      templateRoot = letTemplateOwner(expression);
      letDeclaration = templateRoot;
      if (templateRoot &&
          templateRoot.getVpiKind() == uint32_t(Kind::SeqFormalDecl)) {
        auto parent =
            templateRoot.getParentAttr()
                ? endpoints.find(VPIObjectRefAttr::get(
                      design.getContext(), templateRoot.getParentAttr()))
                : endpoints.end();
        letDeclaration = parent == endpoints.end()
                             ? SimVPIObjectAnchorOp{}
                             : dyn_cast_if_present<SimVPIObjectAnchorOp>(
                                   parent->second.operation);
      }
      if (!letDeclaration ||
          letDeclaration.getVpiKind() != uint32_t(Kind::LetDecl))
        return expression.emitOpError("requires an exact let template owner");
    }
    if (auto subject = expression.getMatchedSubjectAttr()) {
      auto target = endpoints.find(subject);
      if (target == endpoints.end() ||
          target->second.kind != expression.getVpiKind())
        return expression.emitOpError(
            "matched subject must retain the exact operand kind");
      auto core =
          dyn_cast_if_present<SimVPIExpressionDeclOp>(target->second.operation);
      if (formalProjection) {
        auto formal =
            dyn_cast_if_present<SimVPIObjectAnchorOp>(target->second.operation);
        auto declaration = lexicalAssertion(expression, /*bodyOnly=*/true);
        if (!declaration || !formal ||
            formal.getParentAttr() != FlatSymbolRefAttr::get(declaration) ||
            (target->second.semantic &&
             target->second.semantic.getKind() == VPITypeKind::Property))
          return expression.emitOpError(
              "requires a formal of its exact assertion declaration");
      } else if (core ? (core.getMatchedSubjectAttr() ||
                         core.getOwner() != self || core.getSelector() != 0 ||
                         get<metadata::VpiExpressionIdentifier>(expression))
                      : !target->second.semantic)
        return expression.emitOpError("matched subject must retain an owned "
                                      "expression or typed declaration");
      if (auto identifier = get<metadata::VpiExpressionIdentifier>(expression))
        if (identifier.empty() ||
            llvm::any_of(identifier.getValue(), [](unsigned char byte) {
              return byte <= 32 || byte == 127;
            }))
          return expression.emitOpError(
              "requires an exact matched subject identifier");
      if (llvm::none_of(outgoing[self], [](auto relation) {
            return relation.getSelector() == uint32_t(Relation::MatchItemRel);
          }))
        return expression.emitOpError(
            "match-item projection requires at least one item");
      for (auto relation : outgoing[self]) {
        if (relation.getSelector() == uint32_t(Kind::Attribute))
          continue;
        auto item = endpoints.find(relation.getTarget());
        if (relation.getSelector() != uint32_t(Relation::MatchItemRel) ||
            relation.getMode() != VPIRelationMode::Iterate ||
            item == endpoints.end())
          return expression.emitOpError(
              "projection requires an exact match-item relation");
        auto call =
            dyn_cast_if_present<SimVPICallDeclOp>(item->second.operation);
        bool assignment =
            isa_and_nonnull<SimVPIExpressionDeclOp>(item->second.operation) &&
            reflection::isVPIMatchAssignment(item->second.kind);
        if (!assignment && (!call || !call.getIsMatchItem() ||
                            call.getScopeId() != *expression.getScopeId()))
          return expression.emitOpError(
              "projection items require an owned assignment or an exact "
              "expression call in the same scope");
        if (call && (get<metadata::VpiExpressionIdentifier>(relation) ||
                     !usedMatchCalls.insert(call).second))
          return relation.emitOpError(
              "match call requires one projection slot without a leaf name");
      }
      continue;
    }

    DenseMap<uint32_t, SmallVector<Endpoint>> children;
    auto ordered = outgoing[self];
    llvm::sort(ordered, [](auto left, auto right) {
      return std::tuple(left.getSelector(), left.getMode(), left.getOrdinal()) <
             std::tuple(right.getSelector(), right.getMode(),
                        right.getOrdinal());
    });
    bool assertionStructure =
        reflection::isVPIStructuredAssertionExpression(expression.getVpiKind());
    uint32_t code = expression.getOpType().value_or(0);
    bool plainOperator = expression.getSourceOnly() &&
                         expression.getVpiKind() == uint32_t(Kind::Operation) &&
                         !expression.getSourceFlags().value_or(0);
    for (auto relation : ordered) {
      if (relation.getSelector() == uint32_t(Relation::MatchItemRel))
        return expression.emitOpError(
            "match items require a source projection");
      if (!reflection::isVPIComputedChildRelation(expression.getVpiKind(),
                                                  relation.getSelector())) {
        if (reflection::isVPIClockingReference(expression.getVpiKind()) &&
            relation.getSelector() != uint32_t(Relation::UseRel))
          return expression.emitOpError(
              "clocking reference requires a computed relation");
        continue;
      }
      auto target = endpoints.find(relation.getTarget());
      bool lexicalOperand = false;
      if (lexicalBound) {
        if (target == endpoints.end())
          return relation.emitOpError(
              "lexical bound requires an exact operand");
        auto boundChild = dyn_cast_if_present<SimVPIExpressionDeclOp>(
            target->second.operation);
        bool boundOperator =
            boundChild &&
            (boundChild.getSourceFlags() ==
                 reflection::expressionLexicalBound ||
             reflection::isVPILexicalFunctionCall(boundChild.getVpiKind()));
        auto type = target->second.semantic;
        while (type && type.getKind() == VPITypeKind::PackedArray &&
               type.getChildren().size() == 1)
          type = cast<VPITypeSemanticsAttr>(type.getChildren()[0]);
        bool lexicalConstant =
            reflection::isVPIConstantDeclaration(target->second.kind) &&
            target->second.frozen &&
            getPackedWidth(target->second.frozen.getType()).value_or(0) &&
            type &&
            (isIntegral(type) || type.getKind() == VPITypeKind::Enum ||
             type.getKind() == VPITypeKind::PackedStruct ||
             type.getKind() == VPITypeKind::PackedUnion);
        bool declaration =
            lexicalCall && relation.getSelector() == uint32_t(Kind::Function) &&
            target->second.kind == uint32_t(Kind::Function) &&
            bool(get<metadata::VpiExpressionIdentifier>(relation));
        bool queriedDeclaration =
            typeQuery &&
            relation.getSelector() == uint32_t(Relation::ArgumentRel) &&
            target->second.semantic &&
            reflection::isVPIVariableOrNetDeclaration(target->second.kind);
        lexicalOperand = isBoundFormal(target->second) || boundOperator ||
                         lexicalConstant || declaration || queriedDeclaration;
        if (!lexicalOperand)
          return relation.emitOpError(
              "lexical bound requires integral constants or exact formals");
      }
      bool formalOperand =
          target != endpoints.end() &&
          reflection::isVPIAssertionFormal(target->second.kind);
      if (formalOperand) {
        auto *declarationObject = target->second.operation;
        if (auto projection = dyn_cast_if_present<SimVPIExpressionDeclOp>(
                declarationObject)) {
          auto subject = endpoints.find(projection.getMatchedSubjectAttr());
          declarationObject =
              subject == endpoints.end() ? nullptr : subject->second.operation;
        }
        auto formal =
            dyn_cast_if_present<SimVPIObjectAnchorOp>(declarationObject);
        auto declaration =
            letTemplate ? letDeclaration : lexicalAssertion(expression);
        if (!formal || !declaration ||
            formal.getParentAttr() != FlatSymbolRefAttr::get(declaration) ||
            (letTemplate && templateRoot != declaration &&
             formal.getOwnerOrdinal() >= templateRoot.getOwnerOrdinal()))
          return relation.emitOpError(
              "requires a formal of its exact declaration");
        if (auto type = formal.getVpiTypeAttr();
            type && (expression.getSourceFlags().value_or(0) &
                     reflection::expressionTemporal)) {
          uint64_t ordinal = relation.getOrdinal();
          if ((type.getKind() == VPITypeKind::Property &&
               reflection::vpiTemporalOperandRequiresSequence(code, ordinal)) ||
              (type.getKind() == VPITypeKind::Sequence &&
               reflection::vpiTemporalOperandExcludesSequenceFormal(code,
                                                                    ordinal)))
            return relation.emitOpError(
                "formal type is invalid in this assertion operand");
        }
        if (reflection::isVPIMatchAssignment(expression.getVpiKind()) &&
            (!isIntegral(target->second.semantic) || !target->second.width))
          return relation.emitOpError(
              "match assignment requires a typed integral formal");
      }
      bool sourceOnlyChild =
          target != endpoints.end() &&
          isa_and_nonnull<SimVPIExpressionDeclOp>(target->second.operation) &&
          cast<SimVPIExpressionDeclOp>(target->second.operation)
              .getSourceOnly();
      bool zeroChild =
          target != endpoints.end() && zeroReplication(target->second);
      if (zeroChild &&
          ((expression.getSourceOnly() && !zero) ||
           !reflection::isVPIConcatenationDataOperand(
               expression.getVpiKind(), code, relation.getOrdinal())))
        return relation.emitOpError(
            "zero replication requires a concatenated data operand");
      if (zero && !zeroChild &&
          (target == endpoints.end() || !target->second.width ||
           !isIntegral(target->second.semantic)))
        return relation.emitOpError(
            "zero replication requires integral operands");
      if (target != endpoints.end() &&
          expression.getVpiKind() == uint32_t(Kind::DelayControl) &&
          ((!isa_and_nonnull<SimVPIExpressionDeclOp>(
                target->second.operation) &&
            !reflection::isVPIConstantDeclaration(target->second.kind)) ||
           (sourceOnlyChild &&
            cast<SimVPIExpressionDeclOp>(target->second.operation)
                    .getSourceFlags() != reflection::expressionOneStep)))
        return expression.emitOpError(
            "clocking delay requires a constant expression");
      if (reflection::isVPIMatchAssignment(expression.getVpiKind()) &&
          sourceOnlyChild)
        return expression.emitOpError(
            "match assignment operands require typed expressions");
      bool invocationLeaf = target != endpoints.end() &&
                            reflection::isVPIInvocationLeaf(
                                expression.getVpiKind(), relation.getSelector(),
                                target->second.kind);
      if (invocationLeaf &&
          target->second.kind != uint32_t(Kind::SequenceDecl) &&
          target->second.kind != uint32_t(Kind::Function) &&
          target->second.kind != uint32_t(Kind::NamedEvent) &&
          !borrowedLeafType(target->second))
        return expression.emitOpError(
            "sequence argument declaration requires exact type metadata");
      uint32_t selector = relation.getSelector();
      bool clockExpression = reflection::isVPIClockExpressionSlot(
          expression.getVpiKind(), selector);
      bool clockDeclaration =
          target != endpoints.end() &&
          target->second.kind != uint32_t(Kind::NamedEvent) &&
          expression.getVpiKind() == uint32_t(Kind::EventControl) &&
          reflection::isVPIVariableOrNetDeclaration(target->second.kind);
      if (clockDeclaration) {
        auto type = borrowedLeafType(target->second);
        if (!type)
          return expression.emitOpError(
              "clocking event declaration requires exact type metadata");
        // IEEE 1800-2023 6.4 and 9.4.2. Event conditions are singular.
        switch (type.getKind()) {
        case VPITypeKind::UnpackedArray:
        case VPITypeKind::UnpackedOpenArray:
        case VPITypeKind::UnpackedStruct:
        case VPITypeKind::UnpackedUnion:
        case VPITypeKind::DynamicArray:
        case VPITypeKind::Queue:
        case VPITypeKind::AssocArray:
          return expression.emitOpError(
              "clocking event requires a singular condition");
        default:
          break;
        }
      }
      bool eventOperand =
          plainOperator &&
          reflection::vpiClockOperandPermitsEvent(code, relation.getOrdinal());
      bool namedEvent = target != endpoints.end() &&
                        target->second.kind == uint32_t(Kind::NamedEvent);
      if (namedEvent && !letTemplate && !invocationLeaf && !eventOperand &&
          !clockExpression)
        return expression.emitOpError(
            "named event requires an event operand slot");
      bool borrowed = invocationLeaf || clockDeclaration || namedEvent ||
                      formalOperand || lexicalOperand ||
                      (letTemplate && target != endpoints.end() &&
                       borrowedLeafType(target->second));
      bool virtualClockPrefix =
          target != endpoints.end() &&
          expression.getVpiKind() == uint32_t(Kind::ClockingBlock) &&
          target->second.kind == uint32_t(Kind::VirtualInterfaceVar) &&
          target->second.semantic &&
          target->second.semantic.getKind() == VPITypeKind::VirtualInterface;
      bool floatingDelay =
          target != endpoints.end() &&
          expression.getVpiKind() == uint32_t(Kind::DelayControl) &&
          isFloating(target->second.semantic);
      bool floatingOperand =
          target != endpoints.end() &&
          (letTemplate ||
           expression.getOpType() == reflection::vpiMinTypMaxOperation ||
           expression.getOpType() == reflection::vpiPathDelayListOperation ||
           isRealArithmetic(expression)) &&
          isFloating(target->second.semantic);
      bool selectParent =
          selector == uint32_t(Relation::ParentRel) &&
          (expression.getVpiKind() == uint32_t(Kind::VarSelect) ||
           get<metadata::VpiExpressionMemberIndex>(expression));
      // IEEE 1800-2023 37.59: a call operand is the call occurrence in the
      // same scope; its elaborated result type types the operand.
      auto callOperand =
          target == endpoints.end()
              ? SimVPICallDeclOp{}
              : dyn_cast_if_present<SimVPICallDeclOp>(target->second.operation);
      if (callOperand && (callOperand.getStatementId() ||
                          callOperand.getIsMatchItem() ||
                          callOperand.getScopeId() != expression.getScopeId()))
        return relation.emitOpError(
            "call operand requires an expression call in the same scope");
      if (target == endpoints.end() ||
          (!zeroChild && !borrowed && !virtualClockPrefix && !floatingDelay &&
           !floatingOperand && !selectParent &&
           (!isIntegral(target->second.semantic) || !target->second.width) &&
           !(expression.getSourceOnly() && sourceOnlyChild)))
        return expression.emitOpError("expression operand requires an exact "
                                      "integral value or source-only syntax");
      bool propertyValue = reflection::isVPIAssertionValueControlSlot(
          expression.getVpiKind(), selector);
      if (sourceOnlyChild &&
          (plainOperator || clockExpression || propertyValue)) {
        auto child = cast<SimVPIExpressionDeclOp>(target->second.operation);
        if (!reflection::isVPISourceControlOperand(
                child.getVpiKind(), child.getOpType().value_or(0),
                child.getSourceFlags().value_or(0) != 0,
                clockExpression || eventOperand))
          return expression.emitOpError(
              "control slot requires an ordinary value or clock expression");
      }
      bool operand = selector == uint32_t(Relation::OperandRel);
      if (assertionStructure)
        for (auto slot : reflection::vpiAssertionOperandRanges(
                 expression.getVpiKind(), systemCall ? 1 : 2))
          if (slot.count && slot.selector == selector)
            operand = slot.iterate;
      if (expression.getVpiKind() == uint32_t(Kind::VarSelect) &&
          selector == uint32_t(Relation::IndexRel) &&
          relation.getMode() == VPIRelationMode::Iterate)
        operand = true;
      if (relation.getMode() !=
          (operand ? VPIRelationMode::Iterate : VPIRelationMode::Handle))
        return expression.emitOpError(
            "expression child has the wrong access mode");
      auto &group = children[relation.getSelector()];
      if (relation.getOrdinal() != group.size())
        return expression.emitOpError(
            "expression children require dense source order");
      group.push_back(target->second);
    }
    auto one = [&](Relation selector) -> const Endpoint * {
      auto found = children.find(uint32_t(selector));
      return found != children.end() && found->second.size() == 1
                 ? &found->second.front()
                 : nullptr;
    };
    if (systemCall) {
      if (liveTime) {
        if (!children.empty())
          return expression.emitOpError("simulation time query takes no arguments");
        continue;
      }
      if (children.size() != 1 || !one(Relation::ArgumentRel))
        return expression.emitOpError(
            "lexical system call requires one argument");
      continue;
    }
    if (lexicalCall) {
      auto callee = one(static_cast<Relation>(Kind::Function));
      auto arguments = children.find(uint32_t(Relation::ArgumentRel));
      bool hasArguments = arguments != children.end();
      if (!callee || callee->kind != uint32_t(Kind::Function) ||
          children.size() != 1 + unsigned(hasArguments))
        return expression.emitOpError(
            "lexical call requires one exact function declaration");
      VPIObjectRefAttr reference;
      for (auto relation : ordered)
        if (relation.getSelector() == uint32_t(Kind::Function))
          reference = relation.getTargetAttr();
      // Some lexical function declarations have no IODecl inventory.
      auto formals = functionFormalCounts.find(reference);
      if (formals != functionFormalCounts.end() &&
          formals->second != (hasArguments ? arguments->second.size() : 0))
        return expression.emitOpError(
            "function arguments must match the exact declaration formals");
      continue;
    }
    if (expression.getSourceOnly()) {
      if (reflection::isVPIClockingReference(expression.getVpiKind())) {
        const Endpoint *prefix = one(Relation::PrefixRel);
        bool block = expression.getVpiKind() == uint32_t(Kind::ClockingBlock);
        if (!prefix ||
            (block ? (prefix->kind != uint32_t(Kind::VirtualInterfaceVar) ||
                      isa<SimVPIExpressionDeclOp>(prefix->operation))
                   : (prefix->kind != uint32_t(Kind::ClockingBlock) ||
                      !isa<SimVPIExpressionDeclOp>(prefix->operation) ||
                      prefix->operation->getAttr("clocking_reference_name") !=
                          expression->getAttr("clocking_reference_name"))))
          return expression.emitOpError(
              "clocking reference requires its exact prefix");
      }
      if (expression.getVpiKind() == uint32_t(Kind::DelayControl)) {
        const Endpoint *value = one(Relation::DelayRel);
        if (!value || !validClockingDelay(*value))
          return expression.emitOpError(
              "clocking delay requires a nonnegative constant expression");
      }
      if (reflection::isVPIMatchAssignment(expression.getVpiKind())) {
        const Endpoint *lhs = one(Relation::LhsRel);
        bool hasRhs = one(Relation::RhsRel) != nullptr;
        if (!lhs || hasRhs != (reflection::vpiMatchAssignmentArity(code) == 2))
          return expression.emitOpError(
              "match assignment requires exact written operands");
        for (size_t depth = 0;
             lhs && reflection::isVPIMatchLvalueSelection(lhs->kind) &&
             depth != expressions.size();
             ++depth) {
          auto select =
              dyn_cast_if_present<SimVPIExpressionDeclOp>(lhs->operation);
          lhs = nullptr;
          if (!select)
            break;
          auto edges = outgoing.find(symbolic(select.getSymNameAttr()));
          if (edges == outgoing.end())
            break;
          auto parent = llvm::find_if(edges->second, [](auto relation) {
            return relation.getSelector() == uint32_t(Relation::ParentRel);
          });
          if (parent != edges->second.end()) {
            auto target = endpoints.find((*parent).getTarget());
            if (target != endpoints.end())
              lhs = &target->second;
          }
        }
        auto local =
            lhs ? dyn_cast_if_present<SimVPIObjectAnchorOp>(lhs->operation)
                : SimVPIObjectAnchorOp{};
        if (!isVPIAssertionLocal(local))
          return expression.emitOpError(
              "match assignment LHS must name an assertion local");
        auto declaration = lexicalAssertion(expression);
        if (!declaration ||
            local.getParentAttr() != FlatSymbolRefAttr::get(declaration))
          return expression.emitOpError("match assignment LHS belongs to a "
                                        "different assertion declaration");
        continue;
      }
      if (assertionStructure) {
        uint32_t count = 0;
        for (const auto &group : children)
          count += group.second.size();
        if (!reflection::validVPIAssertionExpressionArity(
                expression.getVpiKind(), count))
          return expression.emitOpError("invalid assertion structure arity");
        for (auto range : reflection::vpiAssertionOperandRanges(
                 expression.getVpiKind(), count)) {
          auto group = children.find(range.selector);
          size_t size = group == children.end() ? 0 : group->second.size();
          if (size != range.count)
            return expression.emitOpError(
                "assertion structure requires its exact child slots");
        }
        if (expression.getVpiKind() == uint32_t(Kind::SequenceInst)) {
          const auto &target = children[uint32_t(Kind::SequenceDecl)].front();
          auto declaration =
              dyn_cast_if_present<SimVPIObjectAnchorOp>(target.operation);
          if (!declaration ||
              sequenceFormalCounts.lookup(
                  FlatSymbolRefAttr::get(declaration)) != count - 1)
            return expression.emitOpError(
                "sequence arguments must match the exact declaration formals");
        }
        if (expression.getVpiKind() == uint32_t(Kind::MulticlockSequenceExpr)) {
          auto first = dyn_cast_if_present<SimVPIExpressionDeclOp>(
              children[uint32_t(Kind::ClockedSeq)].front().operation);
          if (!first || first.getSourceFlags().value_or(0))
            return expression.emitOpError(
                "first clocked sequence cannot have a handoff");
        }
        if (expression.getVpiKind() == uint32_t(Kind::CaseProperty)) {
          bool seenDefault = false;
          for (const Endpoint &target :
               children[uint32_t(Kind::CasePropertyItem)]) {
            auto arm =
                dyn_cast_if_present<SimVPIExpressionDeclOp>(target.operation);
            if (!arm)
              return expression.emitOpError(
                  "case item requires a compact occurrence");
            auto item = outgoing.find(symbolic(arm.getSymNameAttr()));
            bool hasLabels =
                item != outgoing.end() &&
                llvm::any_of(item->second, [](auto edge) {
                  return edge.getSelector() == uint32_t(Relation::ExprRel);
                });
            if (!hasLabels && std::exchange(seenDefault, true))
              return expression.emitOpError(
                  "case property permits at most one default item");
          }
        }
        continue;
      }
      if (expression.getVpiKind() == uint32_t(Kind::Constant)) {
        if (!children.empty())
          return expression.emitOpError(
              "unbounded constant cannot have operands");
        continue;
      }
      // IEEE 1800-2023 37.42 detail 8: an omitted argument has no operands.
      if (expression.getOpType() == reflection::vpiNullOperation) {
        if (!children.empty())
          return expression.emitOpError("an omitted argument has no operands");
        continue;
      }
      auto operands = children.find(uint32_t(Relation::OperandRel));
      if (children.size() != 1 || operands == children.end())
        return expression.emitOpError("source-only operator requires operands");
      bool temporal = expression.getSourceFlags().value_or(0) &
                      reflection::expressionTemporal;
      uint32_t code = *expression.getOpType();
      uint32_t count = operands->second.size();
      bool delayList = code == reflection::vpiPathDelayListOperation;
      if (temporal       ? !reflection::validVPITemporalArity(code, count)
          : delayList    ? !reflection::validVPIPathDelayListArity(count)
          : lexicalBound ? !reflection::validVPILexicalBoundArity(code, count)
                         : !reflection::validVPISourceOnlyArity(code, count))
        return expression.emitOpError(
            "source-only operator requires its exact ordered operands");
      if (zero && (knownInteger(operands->second.front()) != 0 ||
                   !llvm::any_of(ArrayRef(operands->second).drop_front(),
                                 [](const Endpoint &operand) {
                                   return operand.width != 0;
                                 })))
        return expression.emitOpError("zero replication requires a zero "
                                      "multiplier and positive-width data");
      using Bound = reflection::VPITemporalBound;
      auto bound = [&](uint32_t index) -> Bound {
        const auto &endpoint = operands->second[index];
        if (isBoundFormal(endpoint)) {
          if (!lexicalAssertion(expression, /*bodyOnly=*/true))
            return {};
          return {Bound::Symbolic, index};
        }
        auto literal =
            dyn_cast_if_present<SimVPIExpressionDeclOp>(endpoint.operation);
        if (literal &&
            (literal.getSourceFlags() == reflection::expressionLexicalBound ||
             reflection::isVPILexicalFunctionCall(literal.getVpiKind()))) {
          if (!lexicalAssertion(expression, /*bodyOnly=*/true))
            return {};
          if (reflection::isVPILexicalFunctionCall(literal.getVpiKind())) {
            if (auto value = constantLeaf(endpoint)) {
              auto known = knownVPIConstantInteger(
                  *value, endpoint.semantic.getIsSigned());
              return known && *known >= 0
                         ? Bound{Bound::Finite, uint64_t(*known)}
                         : Bound{};
            }
            return {Bound::Symbolic, index};
          }
          SmallVector<SimVPIExpressionDeclOp> pending{literal};
          DenseSet<Operation *> visited;
          while (!pending.empty()) {
            auto current = pending.pop_back_val();
            if (!visited.insert(current).second)
              return {};
            auto children = outgoing.find(symbolic(current.getSymNameAttr()));
            if (children == outgoing.end())
              return {};
            for (auto relation : children->second) {
              if (relation.getSelector() != uint32_t(Relation::OperandRel))
                continue;
              auto child = endpoints.find(relation.getTarget());
              if (child == endpoints.end())
                return {};
              if (isBoundFormal(child->second))
                return {Bound::Symbolic, index};
              if (auto op = dyn_cast_if_present<SimVPIExpressionDeclOp>(
                      child->second.operation);
                  op) {
                if (reflection::isVPILexicalFunctionCall(op.getVpiKind()))
                  return {Bound::Symbolic, index};
                if (op.getSourceFlags() == reflection::expressionLexicalBound)
                  pending.push_back(op);
              }
            }
          }
          return {};
        }
        if (literal && literal.getVpiKind() == uint32_t(Kind::Constant) &&
            literal.getSourceOnly())
          return {Bound::Unbounded};
        auto value = constantLeaf(endpoint);
        if (!literal || !value)
          return {};
        auto known =
            knownVPIConstantInteger(*value, endpoint.semantic.getIsSigned());
        return known && *known >= 0 ? Bound{Bound::Finite, uint64_t(*known)}
                                    : Bound{};
      };
      auto equalBounds = [&](uint64_t left, uint64_t right) {
        const auto &leftRoot = operands->second[left];
        const auto &rightRoot = operands->second[right];
        if (leftRoot.operation == rightRoot.operation &&
            leftRoot.scope == rightRoot.scope)
          return true;
        if (leftRoot.kind != rightRoot.kind ||
            (leftRoot.kind != uint32_t(Kind::Operation) &&
             !reflection::isVPILexicalFunctionCall(leftRoot.kind)))
          return false;
        auto getOperands = [&](SimVPIExpressionDeclOp op) {
          SmallVector<const Endpoint *> result;
          auto children = outgoing.find(symbolic(op.getSymNameAttr()));
          if (children == outgoing.end())
            return result;
          auto isOperand = [](SimVPIRelationDeclOp relation) {
            return relation.getSelector() == uint32_t(Relation::OperandRel) ||
                   relation.getSelector() == uint32_t(Relation::ArgumentRel);
          };
          result.resize(llvm::count_if(children->second, isOperand), nullptr);
          for (auto relation : children->second) {
            if (!isOperand(relation))
              continue;
            auto endpoint = endpoints.find(relation.getTarget());
            if (relation.getOrdinal() >= result.size() ||
                endpoint == endpoints.end())
              return SmallVector<const Endpoint *>{};
            result[relation.getOrdinal()] = &endpoint->second;
          }
          return result;
        };
        SmallVector<std::pair<const Endpoint *, const Endpoint *>> pending{
            {&leftRoot, &rightRoot}};
        DenseSet<std::pair<Operation *, Operation *>> visited;
        while (!pending.empty()) {
          auto [lhs, rhs] = pending.pop_back_val();
          if (!lhs || !rhs)
            return false;
          if (lhs->operation == rhs->operation && lhs->scope == rhs->scope)
            continue;
          auto leftOp =
              dyn_cast_if_present<SimVPIExpressionDeclOp>(lhs->operation);
          auto rightOp =
              dyn_cast_if_present<SimVPIExpressionDeclOp>(rhs->operation);
          if (!leftOp || !rightOp || lhs->kind != rhs->kind ||
              !visited.insert({lhs->operation, rhs->operation}).second)
            return false;
          if (lhs->kind == uint32_t(Kind::Constant)) {
            if (lhs->semantic != rhs->semantic || lhs->frozen != rhs->frozen ||
                get<metadata::VpiEnumTypespec>(leftOp) !=
                    get<metadata::VpiEnumTypespec>(rightOp) ||
                leftOp->getAttr("unbased_literal_spelling") !=
                    rightOp->getAttr("unbased_literal_spelling"))
              return false;
            continue;
          }
          if (lhs->kind == uint32_t(Kind::FuncCall)) {
            auto function = [&](SimVPIExpressionDeclOp op) -> VPIObjectRefAttr {
              auto entries = outgoing.find(symbolic(op.getSymNameAttr()));
              if (entries != outgoing.end())
                for (auto edge : entries->second)
                  if (edge.getSelector() == uint32_t(Kind::Function))
                    return edge.getTarget();
              return {};
            };
            if (function(leftOp) != function(rightOp))
              return false;
          } else if (lhs->kind == uint32_t(Kind::SysFuncCall)) {
            if (reflection::lexicalSystemFunction(
                    leftOp->getAttrOfType<StringAttr>("lexical_system_call")
                        .getValue()) !=
                reflection::lexicalSystemFunction(
                    rightOp->getAttrOfType<StringAttr>("lexical_system_call")
                        .getValue()))
              return false;
          } else if (leftOp.getOpType() != rightOp.getOpType()) {
            return false;
          }
          auto leftOperands = getOperands(leftOp);
          auto rightOperands = getOperands(rightOp);
          if (leftOperands.size() != rightOperands.size())
            return false;
          for (auto [lchild, rchild] : llvm::zip(leftOperands, rightOperands))
            pending.emplace_back(lchild, rchild);
        }
        return true;
      };
      if (temporal && !reflection::validVPITemporalBounds(
                          code, count,
                          expression.getSourceFlags().value_or(0) &
                              reflection::expressionStrong,
                          bound, equalBounds))
        return expression.emitOpError("invalid temporal bound operands");
      uint32_t first =
          temporal ? reflection::firstVPITemporalBound(code) : UINT32_MAX;
      for (uint32_t index = 0; index < std::min(count, first); ++index) {
        auto literal = dyn_cast_if_present<SimVPIExpressionDeclOp>(
            operands->second[index].operation);
        // A constant with match items, as in (1, x = n), is source only too.
        if (literal && literal.getVpiKind() == uint32_t(Kind::Constant) &&
            literal.getSourceOnly() && !literal.getMatchedSubjectAttr())
          return expression.emitOpError(
              "unbounded constant requires a temporal upper bound slot");
      }
      continue;
    }
    if (floatingLiteralValue(expression)) {
      if (!children.empty())
        return expression.emitOpError(
            "floating literal cannot have value operands");
      continue;
    }
    bool realtimeResult = isFloating(expression.getVpiTypeAttr());
    uint64_t width = realtimeResult
                         ? 64
                         : *getPackedWidth(expression.getTypeAttr().getValue());
    switch (static_cast<Kind>(expression.getVpiKind())) {
    case Kind::Constant:
      if (!children.empty())
        return expression.emitOpError("constant cannot have value operands");
      break;
    case Kind::Operation: {
      auto &operands = children[uint32_t(Relation::OperandRel)];
      uint32_t code = *expression.getOpType();
      if (code != concatOp && code != multiConcatOp) {
        SmallVector<reflection::VPIIntegralExpressionShape, 3> shapes;
        uint32_t realtimeOperands = 0;
        for (const auto &operand : operands) {
          auto child =
              dyn_cast_if_present<SimVPIExpressionDeclOp>(operand.operation);
          bool realtime = isFloating(operand.semantic);
          if (realtime && shapes.size() < 3)
            realtimeOperands |= 1u << shapes.size();
          shapes.push_back(
              {realtime ? 64 : operand.width, operand.semantic.getIsSigned(),
               operand.semantic.getIsFourState(),
               child ? uint32_t(child.getOpType().value_or(0)) : 0});
        }
        auto semantic = expression.getVpiTypeAttr();
        reflection::VPIIntegralExpressionShape resultShape{
            width, semantic.getIsSigned(), semantic.getIsFourState()};
        if (isRealArithmetic(expression)) {
          if (children.size() != 1 ||
              !reflection::validVPIRealArithmetic(
                  code, shapes.data(), shapes.size(), realtimeOperands != 0))
            return expression.emitOpError("invalid real arithmetic operands");
          break;
        }
        if (code == reflection::vpiMinTypMaxOperation && realtimeResult) {
          uint32_t selected = reflection::vpiMinTypMaxOperand(
              expression.getSourceFlags().value_or(0));
          if (selected >= operands.size() ||
              operands[selected].semantic.getKind() != semantic.getKind())
            return expression.emitOpError(
                "selected min/typ/max operand has a different floating type");
        }
        if (children.size() != 1 ||
            !(code == reflection::vpiMinTypMaxOperation
                  ? reflection::validVPIMinTypMaxOperator(
                        resultShape, shapes.data(), shapes.size(),
                        expression.getSourceFlags().value_or(0), realtimeResult,
                        realtimeOperands)
                  : reflection::validVPIIntegralOperator(
                        code, resultShape, shapes.data(), shapes.size())))
          return expression.emitOpError(
              "operator operands disagree with the elaborated result context");
        break;
      }
      bool repeated = expression.getOpType() == multiConcatOp;
      if (children.size() != 1 || operands.size() < (repeated ? 2 : 1))
        return expression.emitOpError(
            "concatenation requires its ordered operands");
      uint64_t sum = 0, multiplier = 1;
      if (repeated) {
        auto value = knownInteger(operands.front());
        if (!value || *value <= 0)
          return expression.emitOpError(
              "replication requires a positive constant multiplier");
        multiplier = *value;
      }
      for (const auto &operand :
           ArrayRef<Endpoint>(operands).drop_front(repeated)) {
        uint64_t bits = operand.width;
        if (bits > UINT64_MAX - sum)
          return expression.emitOpError("concatenation result width overflows");
        sum += bits;
      }
      if (sum > UINT64_MAX / multiplier || sum * multiplier != width)
        return expression.emitOpError(
            "concatenation result width disagrees with operands");
      bool fourState = llvm::any_of(
          ArrayRef<Endpoint>(operands).drop_front(repeated),
          [](const Endpoint &operand) {
            return operand.width && operand.semantic.getIsFourState();
          });
      if (expression.getVpiTypeAttr().getIsSigned() ||
          expression.getVpiTypeAttr().getIsFourState() != fourState)
        return expression.emitOpError("concatenation requires unsigned result "
                                      "and exact operand state domain");
      break;
    }
    case Kind::VarSelect: {
      auto parent = one(Relation::ParentRel);
      auto indices = children.find(uint32_t(Relation::IndexRel));
      if (!parent || !parent->semantic || indices == children.end() ||
          children.size() != 2 || parent->kind != uint32_t(Kind::RegArray) ||
          getVPIVarSelectElement(parent->semantic, indices->second.size()) !=
              expression.getVpiTypeAttr())
        return expression.emitOpError(
            "variable select requires an array and its exact element type");
      break;
    }
    case Kind::NetBit:
    case Kind::RegBit:
    case Kind::BitSelect: {
      auto parent = one(Relation::ParentRel);
      auto index = one(Relation::IndexRel);
      if (children.size() != 2 || !parent || !index || width != 1 ||
          reflection::vpiScalarBitSelectionKind(parent->kind) !=
              expression.getVpiKind())
        return expression.emitOpError("bit selection requires its exact "
                                      "declaration kind and source index");
      bool unitStride =
          parent->semantic.getKind() != VPITypeKind::PackedArray ||
          (parent->semantic.getChildren().size() == 1 &&
           integralWidth(cast<VPITypeSemanticsAttr>(
               parent->semantic.getChildren()[0])) == 1);
      if (!unitStride || expression.getVpiTypeAttr().getIsSigned() ||
          expression.getVpiTypeAttr().getIsFourState() !=
              parent->semantic.getIsFourState())
        return expression.emitOpError("bit selection requires an unsigned "
                                      "scalar in the parent state domain");
      break;
    }
    case Kind::PartSelect:
    case Kind::IndexedPartSelect: {
      bool indexed =
          expression.getVpiKind() == uint32_t(Kind::IndexedPartSelect);
      auto parent = one(Relation::ParentRel);
      auto first =
          one(indexed ? Relation::BaseExprRel : Relation::LeftRangeRel);
      auto last =
          one(indexed ? Relation::WidthExprRel : Relation::RightRangeRel);
      if (children.size() != 3 || !parent || !first || !last)
        return expression.emitOpError(
            "selection requires exact parent and range expressions");
      auto right = knownInteger(*last);
      if (!right)
        return expression.emitOpError(
            "selection width or bound must be constant");
      uint64_t count = 0;
      if (indexed) {
        if (*right <= 0)
          return expression.emitOpError(
              "indexed selection width must be positive");
        count = *right;
      } else {
        auto left = knownInteger(*first);
        if (!left)
          return expression.emitOpError("part-select bounds must be constant");
        uint64_t distance = *left >= *right
                                ? uint64_t(*left) - uint64_t(*right)
                                : uint64_t(*right) - uint64_t(*left);
        if (distance == UINT64_MAX)
          return expression.emitOpError("part-select width overflows");
        count = distance + 1;
      }
      // This slice selects scalar bits or one-bit packed-array elements.
      // Wider packed elements require an exact element-stride projection.
      bool unitStride =
          parent->semantic.getKind() != VPITypeKind::PackedArray ||
          (parent->semantic.getChildren().size() == 1 &&
           integralWidth(cast<VPITypeSemanticsAttr>(
               parent->semantic.getChildren()[0])) == 1);
      if (!unitStride || count != width)
        return expression.emitOpError(
            "selection result requires the exact scalar integral width");
      if (expression.getVpiTypeAttr().getIsSigned() ||
          expression.getVpiTypeAttr().getIsFourState() !=
              parent->semantic.getIsFourState())
        return expression.emitOpError(
            "selection requires unsigned result and the selected state domain");
      if (!indexed) {
        auto range = parent->semantic.getRange().asArrayRef();
        auto left = *knownInteger(*first);
        bool descending = range.size() == 2 ? range[0] >= range[1] : true;
        if (left != *right &&
            (range.size() != 2 || range[0] != range[1] || parent->width > 1) &&
            (left > *right) != descending)
          return expression.emitOpError(
              "part-select direction disagrees with selected range");
      }
      break;
    }
    default:
      if (auto member = get<metadata::VpiExpressionMemberIndex>(expression)) {
        auto parent = one(Relation::ParentRel);
        if (!parent || !parent->semantic || children.size() != 1 ||
            (parent->kind != uint32_t(Kind::StructVar) &&
             parent->kind != uint32_t(Kind::UnionVar)) ||
            member.getUInt() >= parent->semantic.getChildren().size() ||
            parent->semantic.getChildren()[member.getUInt()] !=
                expression.getVpiTypeAttr())
          return expression.emitOpError(
              "member selection requires its exact aggregate field");
        break;
      }
      return expression.emitOpError("unsupported expression kind");
    }
  }
  for (auto expression : expressions) {
    if (expression.getSelector() != uint32_t(Relation::DelayRel))
      continue;
    auto owner = endpoints.find(expression.getOwner());
    if (owner == endpoints.end() ||
        owner->second.kind != uint32_t(Kind::ModPath))
      continue;
    SmallVector<Attribute> pending{symbolic(expression.getSymNameAttr())};
    DenseSet<Attribute> visited;
    while (!pending.empty()) {
      auto reference = pending.pop_back_val();
      if (!visited.insert(reference).second)
        continue;
      auto operand = endpoints.find(reference);
      if (operand == endpoints.end())
        return expression.emitOpError("specify path delay operand is missing");
      if (operand->second.kind == uint32_t(Kind::SpecParam) &&
          (operand->second.scope != owner->second.scope ||
           !operand->second.semantic ||
           operand->second.semantic.getKind() == VPITypeKind::String))
        return expression.emitOpError(
            "specify path delay requires a numeric specparam in its instance");
      auto node = dyn_cast<SimVPIExpressionDeclOp>(operand->second.operation);
      bool list = node == expression &&
                  node.getOpType() == reflection::vpiPathDelayListOperation;
      if ((!node &&
           !reflection::isVPIConstantDeclaration(operand->second.kind)) ||
          (node && node.getSourceOnly() && !list))
        return expression.emitOpError(
            "specify path delay requires constant numeric expressions");
      if (node)
        for (auto relation : outgoing.lookup(reference))
          if (reflection::isVPIComputedChildRelation(node.getVpiKind(),
                                                     relation.getSelector()))
            pending.push_back(relation.getTarget());
    }
  }
  DenseSet<Attribute> proven;
  for (auto expression : expressions) {
    Attribute cursor = symbolic(expression.getSymNameAttr());
    DenseSet<Attribute> visiting;
    SmallVector<Attribute> path;
    while (cursor && !proven.count(cursor)) {
      if (!visiting.insert(cursor).second)
        return expression.emitOpError("expression ownership must be acyclic");
      path.push_back(cursor);
      cursor = parents.lookup(cursor);
    }
    proven.insert(path.begin(), path.end());
  }
  return success();
}
} // namespace talos::sim
