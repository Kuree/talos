//===- DesignDatabaseExpressions.cpp - Expression tables ------------------===//
//
// The expression tables: templates, nodes, operands, leaves and attributes,
// including the constant evaluation that parameter defaults and clocking
// delays need.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseValidator.h"

using namespace talos::runtime::design;

namespace {

std::string_view lexicalSystemFunction(const Database &database,
                                       const uint8_t *shape) {
  std::string_view spelling;
  if (!shape || read16(shape + 4) != 0 ||
      !getString(database, database.strings + read32(shape + 8), spelling))
    return {};
  return talos::reflection::lexicalSystemFunction(spelling);
}

bool expressionIntegral(const Database &database, uint32_t semantic,
                        uint64_t &width, uint32_t &flags,
                        bool allowPackedConstants = false) {
  if (semantic >= database.semanticTypeCount ||
      semanticPackedBitWidth(database, semantic, &width) != TALOS_RT_OK ||
      !width)
    return false;
  flags = read32(database.data + database.semanticTypes +
                 uint64_t{semantic} * kSemanticTypeSize);
  uint32_t kind = flags & UINT32_C(0xff);
  while (kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY) {
    const uint8_t *record = database.data + database.semanticTypes +
                            uint64_t{semantic} * kSemanticTypeSize;
    const uint8_t *edge = database.data + database.semanticTypeEdges +
                          uint64_t{read32(record + 4)} * kSemanticTypeEdgeSize;
    semantic = read32(edge);
    kind = read32(database.data + database.semanticTypes +
                  uint64_t{semantic} * kSemanticTypeSize) &
           UINT32_C(0xff);
  }
  switch (kind) {
  case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
  case TALOS_RT_DESIGN_SEMANTIC_BIT:
  case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
  case TALOS_RT_DESIGN_SEMANTIC_REG:
  case TALOS_RT_DESIGN_SEMANTIC_BYTE:
  case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
  case TALOS_RT_DESIGN_SEMANTIC_INT:
  case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
  case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
  case TALOS_RT_DESIGN_SEMANTIC_TIME:
    return true;
  case TALOS_RT_DESIGN_SEMANTIC_ENUM:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION:
    return allowPackedConstants;
  default:
    return false;
  }
}

// IEEE 1800-2023 6.4 and 9.4.2. A change condition can borrow a singular
// declaration directly, without encoding a computed integral value.
bool expressionSingular(const Database &database, uint32_t semantic) {
  if (semantic >= database.semanticTypeCount)
    return false;
  switch (read32(database.data + database.semanticTypes +
                 uint64_t{semantic} * kSemanticTypeSize) &
          0xff) {
  case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY:
  case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY:
  case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT:
  case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION:
  case TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY:
  case TALOS_RT_DESIGN_SEMANTIC_QUEUE:
  case TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY:
    return false;
  default:
    return true;
  }
}

bool isFloatingLiteralNode(const uint8_t *node) {
  using namespace talos::reflection;
  uint16_t code = read16(node + 2);
  return read16(node) == uint16_t(VPIObjectKind::Constant) &&
         (code == vpiTimeConstant || code == vpiRealConstant);
}

bool frozenExpressionLeaf(const Database &database, uint64_t cursor,
                          VPIFrozenValue &value) {
  uint32_t scope = 0, memberIndex = 0, specialization = 0, packed = 0;
  const uint8_t *member = nullptr;
  if (virtualMemberForCursor(database, cursor, scope, memberIndex, member,
                             nullptr, &specialization))
    return findDefinitionParameterValue(database, specialization, memberIndex,
                                        value);
  return packedObjectReferenceForCursor(database, cursor, packed) &&
         findFrozenValue(database, packed, value);
}

struct EvaluatedIntegerExpression {
  talos::designbytecode::Logic value;
  bool isSigned;

  bool negative() const {
    return isSigned && talos::designbytecode::bit(value.value, value.width - 1);
  }
};

bool clockingDelayIsConstant(const Database &database, const uint8_t *root,
                             const uint8_t *recipe, uint32_t operand) {
  const uint8_t *node = (operand & kExpressionOperandLeafFlag)
                            ? nullptr
                            : expressionNode(database, recipe, operand);
  if (!node || !expressionFloatingKind(database, read32(node + 4)))
    return expressionOperandIsConstant(database, root, recipe, operand);

  // A floating-point skew needs a finite frozen literal or parameter.
  // Inactive alternatives need only pass structural validation.
  VPIFrozenValue frozen{};
  while (!isFloatingLiteralNode(node)) {
    if (read16(node) != uint16_t(talos::reflection::VPIObjectKind::Operation) ||
        read16(node + 2) != talos::reflection::vpiMinTypMaxOperation)
      return false;
    uint32_t selected =
        talos::reflection::vpiMinTypMaxOperand(read32(node + 28));
    if (selected >= read32(node + 12))
      return false;
    uint32_t next =
        read32(database.data + database.expressionOperands +
               (uint64_t{read32(recipe + 12)} + read32(node + 8) + selected) *
                   kExpressionOperandSize);
    if (next & kExpressionOperandLeafFlag) {
      ExpressionLeafInfo leaf;
      return expressionLeaf(database, root, next & ~kExpressionOperandLeafFlag,
                            leaf) &&
             talos::reflection::isVPIConstantDeclaration(leaf.kind) &&
             frozenExpressionLeaf(database, leaf.cursor, frozen) &&
             validClockingDelayLiteral(frozen);
    }
    if (next <= operand)
      return false;
    operand = next;
    node = expressionNode(database, recipe, operand);
    if (!node || !expressionFloatingKind(database, read32(node + 4)))
      return false;
  }
  return expressionFrozen(database, read32(node + 28), frozen) &&
         validClockingDelayLiteral(frozen);
}

std::optional<EvaluatedIntegerExpression>
evaluateIntegerExpression(const Database &database, const uint8_t *root,
                          const uint8_t *recipe, uint32_t operand) {
  using Kind = talos::reflection::VPIObjectKind;
  using Shape = talos::reflection::VPIIntegralExpressionShape;
  using talos::designbytecode::Logic;
  struct Constant {
    Logic value;
    Shape shape;
  };
  // Template structure is proved before root-specific width checks. Still
  // prove effective operand shapes before arithmetic: later nodes have not
  // yet undergone their root-specific type check. No storage or calls enter
  // this proof, and all temporary values are discarded after validation.
  std::unordered_map<uint32_t, Constant> values;
  std::vector<std::pair<uint32_t, bool>> pending{{operand, false}};
  while (!pending.empty()) {
    auto [current, ready] = pending.back();
    pending.pop_back();
    if (values.count(current))
      continue;
    VPIFrozenValue frozen{};
    uint32_t semantic = UINT32_MAX, code = 0;
    const uint8_t *node = nullptr;
    if (current & kExpressionOperandLeafFlag) {
      ExpressionLeafInfo leaf;
      uint32_t ordinal = current & ~kExpressionOperandLeafFlag;
      if (ordinal >= (recipe ? read32(recipe + 20) : 1) ||
          !expressionLeaf(database, root, ordinal, leaf) ||
          (leaf.kind != uint32_t(Kind::Parameter) &&
           leaf.kind != uint32_t(Kind::SpecParam) &&
           leaf.kind != uint32_t(Kind::EnumConst)))
        return std::nullopt;
      semantic = leaf.semantic;
      if (!frozenExpressionLeaf(database, leaf.cursor, frozen))
        return std::nullopt;
    } else {
      node = recipe ? expressionNode(database, recipe, current) : nullptr;
      if (!node)
        return std::nullopt;
      semantic = read32(node + 4);
      if (read16(node) == uint16_t(Kind::Constant)) {
        if (!expressionFrozen(database, read32(node + 28), frozen))
          return std::nullopt;
      } else if (read16(node) == uint16_t(Kind::Operation)) {
        code = read16(node + 2);
        auto descriptor = talos::reflection::findVPISourceOperator(code);
        bool concatenation = code == 33 || code == 34;
        if (concatenation
                ? read32(node + 12) < (code == 34 ? 2u : 1u)
                : (!descriptor || read32(node + 12) != descriptor->arity ||
                   talos::reflection::integralOperatorRule(code) ==
                       talos::reflection::VPIIntegralOperatorRule::Unsupported))
          return std::nullopt;
      } else
        return std::nullopt;
    }
    uint64_t width = 0;
    uint32_t flags = 0;
    if ((!isZeroReplicationNode(node) &&
         !expressionIntegral(database, semantic, width, flags)) ||
        width > UINT32_MAX)
      return std::nullopt;
    Shape shape{width, bool(flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED),
                bool(flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE), code};
    if (!code) {
      uint64_t bytes = (width + 7) / 8;
      if (frozen.bitWidth != width || frozen.payloadSize != bytes * 2 ||
          bool(frozen.kindAndFlags & talos::reflection::frozenValueSigned) !=
              shape.isSigned ||
          bool(frozen.kindAndFlags & talos::reflection::frozenValueFourState) !=
              shape.fourState)
        return std::nullopt;
      Logic value{static_cast<uint32_t>(width), shape.fourState, {}, {}};
      value.value.assign(talos::designbytecode::limbCount(width), 0);
      value.unknown.assign(talos::designbytecode::limbCount(width), 0);
      for (uint64_t byte = 0; byte != bytes; ++byte) {
        value.value[byte / 8] |= uint64_t{frozen.payload[byte]}
                                 << (byte % 8 * 8);
        value.unknown[byte / 8] |= uint64_t{frozen.payload[bytes + byte]}
                                   << (byte % 8 * 8);
      }
      values.emplace(current, Constant{std::move(value), shape});
      continue;
    }
    auto operandAt = [&](uint32_t child) {
      return read32(database.data + database.expressionOperands +
                    (uint64_t{read32(recipe + 12)} + read32(node + 8) + child) *
                        kExpressionOperandSize);
    };
    uint32_t selected = UINT32_MAX;
    if (code == talos::reflection::vpiMinTypMaxOperation) {
      selected = talos::reflection::vpiMinTypMaxOperand(read32(node + 28));
      if (selected >= read32(node + 12))
        return std::nullopt;
    }
    if (!ready) {
      pending.push_back({current, true});
      uint32_t first = selected == UINT32_MAX ? 0 : selected;
      uint32_t end = selected == UINT32_MAX ? read32(node + 12) : selected + 1;
      for (uint32_t child = first; child != end; ++child) {
        uint32_t next = operandAt(child);
        // The on-image parent-before-child order also bounds this worklist.
        if (!(next & kExpressionOperandLeafFlag) && next <= current)
          return std::nullopt;
        pending.push_back({next, false});
      }
      continue;
    }
    if (selected != UINT32_MAX) {
      auto operandValue = values.find(operandAt(selected));
      if (operandValue == values.end())
        return std::nullopt;
      values.emplace(current, Constant{talos::vpiexpression::resized(
                                           operandValue->second.value, width,
                                           operandValue->second.shape.isSigned,
                                           shape.fourState),
                                       shape});
      continue;
    }
    uint32_t count = read32(node + 12);
    if (code == 33 || code == 34) {
      std::vector<Logic> inputs;
      std::vector<Shape> shapes;
      inputs.reserve(count);
      shapes.reserve(count);
      for (uint32_t child = 0; child != count; ++child) {
        auto found = values.find(operandAt(child));
        if (found == values.end())
          return std::nullopt;
        inputs.push_back(found->second.value);
        shapes.push_back(found->second.shape);
      }
      auto joined = talos::vpiexpression::evaluateConcatenation(
          code, shape, inputs.data(), shapes.data(), count);
      if (!joined)
        return std::nullopt;
      values.emplace(current, Constant{std::move(*joined), shape});
      continue;
    }
    std::array<Logic, 3> inputs;
    std::array<Shape, 3> shapes;
    if (count > inputs.size())
      return std::nullopt;
    for (uint32_t child = 0; child != count; ++child) {
      auto found = values.find(operandAt(child));
      if (found == values.end())
        return std::nullopt;
      inputs[child] = found->second.value;
      shapes[child] = found->second.shape;
    }
    if (!talos::reflection::validVPIIntegralOperator(code, shape, shapes.data(),
                                                     count))
      return std::nullopt;
    values.emplace(current, Constant{talos::vpiexpression::evaluate(
                                         code, shape, inputs, shapes),
                                     shape});
  }
  auto found = values.find(operand);
  if (found == values.end())
    return std::nullopt;
  return EvaluatedIntegerExpression{std::move(found->second.value),
                                    found->second.shape.isSigned};
}

bool expressionKnownInteger(const Database &database, const uint8_t *root,
                            const uint8_t *recipe, uint32_t operand,
                            int64_t &result) {
  auto evaluated = evaluateIntegerExpression(database, root, recipe, operand);
  if (!evaluated || !evaluated->value.width ||
      talos::designbytecode::anyUnknown(evaluated->value))
    return false;
  const auto &value = evaluated->value;
  bool negative = evaluated->negative();
  for (uint64_t bit = 64; bit < value.width; ++bit)
    if (talos::designbytecode::bit(value.value, bit) != negative)
      return false;
  uint64_t raw = value.value[0];
  if (value.width < 64 && negative)
    raw |= UINT64_MAX << value.width;
  if ((raw >> 63) != uint64_t(negative))
    return false;
  result = static_cast<int64_t>(raw);
  return true;
}

bool originalBuiltinTypeDefault(const Database &database, uint32_t index,
                                uint32_t &publicKind) {
  if (index >= database.semanticTypeCount)
    return false;
  const uint8_t *type = database.data + database.semanticTypes +
                        uint64_t{index} * kSemanticTypeSize;
  uint32_t encoded = read32(type);
  if (read32(type + 8) || read32(type + 12) != UINT32_MAX ||
      read32(type + 16) != UINT32_MAX || read32(type + 20) || read32(type + 24))
    return false;
  uint32_t kind = encoded & UINT32_C(0xff);
  if ((kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
       kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
       kind == TALOS_RT_DESIGN_SEMANTIC_REG) &&
      (readI64(type + 32) != 0 || readI64(type + 40) != 0))
    return false;
  switch (kind) {
  case TALOS_RT_DESIGN_SEMANTIC_BIT:
  case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
  case TALOS_RT_DESIGN_SEMANTIC_REG:
  case TALOS_RT_DESIGN_SEMANTIC_BYTE:
  case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
  case TALOS_RT_DESIGN_SEMANTIC_INT:
  case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
  case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
  case TALOS_RT_DESIGN_SEMANTIC_TIME:
  case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
  case TALOS_RT_DESIGN_SEMANTIC_REAL:
  case TALOS_RT_DESIGN_SEMANTIC_REALTIME:
  case TALOS_RT_DESIGN_SEMANTIC_STRING:
  case TALOS_RT_DESIGN_SEMANTIC_CHANDLE:
  case TALOS_RT_DESIGN_SEMANTIC_VOID:
    publicKind = (encoded & TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) >>
                 TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT;
    return true;
  default:
    return false;
  }
}

} // namespace

bool design::validateExpressions(
    const Database &database, std::vector<uint8_t> &frozenReferenced,
    std::unordered_set<uint32_t> &unclaimedMatchCalls,
    const std::unordered_set<uint32_t> &operandCalls,
    std::vector<std::pair<uint64_t, uint64_t>> &assertionLexicalUses,
    std::vector<std::pair<uint64_t, uint32_t>> &lexicalCallScopes,
    std::vector<std::pair<uint32_t, uint32_t>> &letFormalProofs,
    const std::vector<std::pair<uint32_t, uint32_t>> &attributeTargets,
    std::unordered_map<uint32_t, uint64_t> &specifyTermSignals,
    std::unordered_map<uint32_t, unsigned> &primitiveDelayArities) {
  using Kind = talos::reflection::VPIObjectKind;
  using Rel = talos::reflection::VPIRelationKind;
  using Mode = talos::reflection::VPITraversalMode;
  std::vector<uint8_t> templatesUsed(database.expressionTemplateCount, 0);
  std::vector<uint8_t> leavesUsed(database.expressionLeafCount, 0);
  std::vector<uint8_t> boundUsed(database.expressionBoundMemberCount, 0);
  std::vector<uint32_t> defaultTemplateOwner(database.expressionTemplateCount,
                                             UINT32_MAX);
  std::vector<uint8_t> defaultRoots(database.definitionMemberCount, 0);
  std::vector<uint32_t> memberDefinitions(database.definitionMemberCount,
                                          UINT32_MAX);
  for (uint32_t index = 0; index != database.definitionCount; ++index) {
    const uint8_t *definition = database.data + database.definitions +
                                uint64_t{index} * kDefinitionSize;
    uint32_t first = read32(definition + 16), count = read32(definition + 20);
    if (uint64_t{first} + count > database.definitionMemberCount)
      return false;
    for (uint32_t member = first; member != first + count; ++member)
      memberDefinitions[member] = index;
  }
  for (uint32_t index = 0; index != database.expressionRootBindingCount;
       ++index) {
    const uint8_t *root = expressionRoot(database, index);
    if (!isDefinitionDefault(root))
      continue;
    // Default relation tokens reserve zero for occurrence-mode root groups and
    // encode the instance binding as index + 1 below the two virtual tag bits.
    if (database.definitionBindingCount > kVirtualScopeMask)
      return false;
    uint32_t owner = read32(root), recipe = read32(root + 4);
    if (owner >= database.definitionMemberCount || defaultRoots[owner]++)
      return false;
    if (!isConcreteTypeDefault(root) && recipe != UINT32_MAX) {
      if (recipe >= database.expressionTemplateCount ||
          defaultTemplateOwner[recipe] != UINT32_MAX)
        return false;
      defaultTemplateOwner[recipe] = owner;
    }
  }
  for (uint32_t index = 0; index != database.definitionMemberCount; ++index) {
    const uint8_t *member = database.data + database.definitionMembers +
                            uint64_t{index} * kDefinitionMemberSize;
    if (bool(read16(member + 18) & kDefinitionParameterOriginalDefault) !=
        bool(defaultRoots[index]))
      return false;
  }
  for (uint32_t index = 0; index != database.definitionBindingCount; ++index) {
    const uint8_t *binding = database.data + database.definitionBindings +
                             uint64_t{index} * kDefinitionBindingSize;
    uint32_t definitionIndex = read32(binding + 4);
    if (definitionIndex >= database.definitionCount)
      return false;
    const uint8_t *definition = database.data + database.definitions +
                                uint64_t{definitionIndex} * kDefinitionSize;
    uint64_t endpoint = read32(binding + 12);
    uint32_t first = read32(definition + 16), count = read32(definition + 20);
    if (uint64_t{first} + count > database.definitionMemberCount)
      return false;
    for (uint32_t ordinal = 0; ordinal != count; ++ordinal) {
      const uint8_t *member = database.data + database.definitionMembers +
                              uint64_t{first + ordinal} * kDefinitionMemberSize;
      if (!definitionAssignment(member) &&
          read16(member + 16) != uint32_t(Kind::IODecl))
        continue;
      if (endpoint >= database.definitionMemberEndpointCount)
        return false;
      uint32_t target =
          read32(database.data + database.definitionMemberEndpoints +
                 endpoint++ * kDefinitionMemberEndpointSize);
      if (definitionAssignment(member)) {
        if (target >= boundUsed.size())
          return false;
        boundUsed[target] = 1;
      }
    }
  }
  uint64_t nextNode = 0, nextOperand = 0, nextShape = 0;
  std::unordered_set<std::string> templateKeys;
  std::vector<bool> symbolicBoundTemplates;
  auto isBoundFormalType = [&](uint32_t kind, uint32_t semantic) {
    if (!talos::reflection::isVPIAssertionFormal(kind))
      return false;
    if (semantic == UINT32_MAX)
      return true;
    if (semantic >= database.semanticTypeCount)
      return false;
    uint32_t type = read32(database.data + database.semanticTypes +
                           uint64_t{semantic} * kSemanticTypeSize) &
                    0xff;
    return type == TALOS_RT_DESIGN_SEMANTIC_SHORT_INT ||
           type == TALOS_RT_DESIGN_SEMANTIC_INT ||
           type == TALOS_RT_DESIGN_SEMANTIC_LONG_INT;
  };
  auto isLexicalBound = [](const uint8_t *node) {
    return node &&
           ((talos::reflection::isVPILexicalFunctionCall(read16(node)) &&
             talos::reflection::vpiTimeQuery(read16(node), read16(node + 2)) ==
                 talos::reflection::VPITimeQuery::None) ||
            (read16(node) == uint32_t(Kind::Operation) &&
             read32(node + 4) == UINT32_MAX &&
             read32(node + 28) == talos::reflection::expressionLexicalBound));
  };
  for (uint32_t index = 0; index != database.expressionTemplateCount; ++index) {
    const uint8_t *recipe = database.data + database.expressionTemplates +
                            uint64_t{index} * kExpressionTemplateSize;
    uint32_t definition = read32(recipe), first = read32(recipe + 4),
             count = read32(recipe + 8);
    uint32_t operands = read32(recipe + 16), leaves = read32(recipe + 20);
    if ((definition != UINT32_MAX && definition >= database.definitionCount) ||
        !count || count >= kExpressionCursorFlag || first != nextNode ||
        read32(recipe + 12) != nextOperand ||
        read32(recipe + 24) != nextShape ||
        uint64_t{first} + count > database.expressionNodeCount ||
        nextOperand + operands > database.expressionOperandCount ||
        nextShape + leaves > database.expressionLeafShapeCount)
      return false;
    bool definitionDefault = defaultTemplateOwner[index] != UINT32_MAX;
    if (definitionDefault &&
        definition != memberDefinitions[defaultTemplateOwner[index]])
      return false;
    std::vector<uint8_t> owned(count, 0), leafUsed(leaves, 0);
    owned[0] = 1;
    uint64_t nextLocalOperand = 0;
    for (uint32_t ordinal = 0; ordinal != count; ++ordinal) {
      const uint8_t *node = expressionNode(database, recipe, ordinal);
      uint32_t start = read32(node + 8), size = read32(node + 12);
      uint64_t width = 0;
      uint32_t flags = 0;
      bool sourceOnly = read32(node + 4) == UINT32_MAX;
      bool floatingLiteral = isFloatingLiteralNode(node);
      Kind kind = static_cast<Kind>(read16(node));
      bool systemCall = kind == Kind::SysFuncCall;
      bool lexicalCall =
          talos::reflection::isVPILexicalFunctionCall(uint32_t(kind));
      uint16_t code = read16(node + 2);
      auto timeQuery = talos::reflection::vpiTimeQuery(uint32_t(kind), code);
      bool liveTime = timeQuery != talos::reflection::VPITimeQuery::None;
      bool minTypMax = kind == Kind::Operation &&
                       code == talos::reflection::vpiMinTypMaxOperation;
      bool delayList = kind == Kind::Operation &&
                       code == talos::reflection::vpiPathDelayListOperation;
      // IEEE 1800-2023 37.42 detail 8: null and an omitted argument are whole
      // system call arguments.
      bool nullArgument =
          kind == Kind::Constant && code == talos::reflection::vpiNullConstant;
      bool omittedArgument = kind == Kind::Operation &&
                             code == talos::reflection::vpiNullOperation;
      if ((nullArgument || omittedArgument) && (!sourceOnly || ordinal != 0))
        return false;
      if (delayList && (!sourceOnly || ordinal != 0 || definitionDefault))
        return false;
      uint32_t floatingKind =
          expressionFloatingKind(database, read32(node + 4));
      bool realArithmetic = floatingKind && kind == Kind::Operation &&
                            talos::reflection::vpiRealArithmeticArity(code);
      bool enumConstant = false;
      uint32_t semanticIndex = read32(node + 4);
      if (kind == Kind::Constant &&
          semanticIndex < database.semanticTypeCount) {
        const uint8_t *type = database.data + database.semanticTypes +
                              uint64_t{semanticIndex} * kSemanticTypeSize;
        enumConstant = (read32(type) & 0xff) == TALOS_RT_DESIGN_SEMANTIC_ENUM &&
                       read32(type + 16) != UINT32_MAX;
      }
      if ((enumConstant && (ordinal == 0 || definitionDefault ||
                            code != talos::reflection::vpiIntegerConstant)) ||
          start != nextLocalOperand || uint64_t{start} + size > operands ||
          (!sourceOnly && !floatingKind &&
           !expressionIntegral(database, semanticIndex, width, flags,
                               /*allowPackedConstants=*/enumConstant)))
        return false;
      if (floatingKind) {
        if (!floatingLiteral &&
            (definitionDefault ||
             (!minTypMax && !realArithmetic &&
              timeQuery != talos::reflection::VPITimeQuery::Realtime)))
          return false;
        width = 64;
      }
      if (floatingLiteral &&
          floatingKind != (code == talos::reflection::vpiTimeConstant
                               ? TALOS_RT_DESIGN_SEMANTIC_REALTIME
                               : TALOS_RT_DESIGN_SEMANTIC_REAL))
        return false;
      nextLocalOperand += size;
      uint32_t file = read32(node + 16);
      std::string_view text;
      if ((file == UINT32_MAX && (read32(node + 20) || read32(node + 24))) ||
          (file != UINT32_MAX &&
           (!getString(database, database.strings + file, text) ||
            text.empty())))
        return false;
      if ((kind == Kind::EventControl || kind == Kind::DelayControl) &&
          ordinal != 0)
        return false; // The declaration owns the complete timing control.
      bool clockingReference = isClockingReferenceNode(node);
      if (clockingReference) {
        uint32_t name = read32(node + 28);
        uint64_t offset = database.strings + name;
        if ((!ordinal && kind == Kind::ClockingBlock) || !name ||
            !getString(database, offset, text) || text.empty() ||
            database.data[offset - 1] != 0)
          return false;
      }
      if (minTypMax && (sourceOnly || talos::reflection::vpiMinTypMaxOperand(
                                          read32(node + 28)) >= 3))
        return false;
      bool assertionStructure =
          talos::reflection::isVPIStructuredAssertionExpression(uint32_t(kind));
      auto assertionSlots = talos::reflection::vpiAssertionOperandRanges(
          uint32_t(kind), size - unsigned(systemCall));
      uint32_t sourceFlags =
          sourceOnly && !clockingReference
              ? talos::reflection::expressionSourceFlags(read32(node + 28))
              : 0;
      bool matchProjection =
          sourceOnly &&
          sourceFlags == talos::reflection::expressionMatchProjection;
      bool matchAssignment =
          talos::reflection::isVPIMatchAssignment(uint32_t(kind));
      if (matchProjection &&
          (definitionDefault || code || size < 2 ||
           !(talos::reflection::isVPIAssertionFormal(uint32_t(kind)) ||
             talos::reflection::findVPITraversal(
                 uint32_t(kind), uint32_t(Rel::MatchItemRel), Mode::Iterate))))
        return false;
      if (matchAssignment &&
          (!sourceOnly || definitionDefault || sourceFlags ||
           !talos::reflection::vpiMatchAssignmentArity(code) ||
           size != talos::reflection::vpiMatchAssignmentArity(code)))
        return false;
      if (liveTime) {
        using talos::reflection::VPITimeQuery;
        if (sourceOnly || size != 1 || read32(node + 28) != UINT32_MAX ||
            (timeQuery == VPITimeQuery::Realtime
                 ? !floatingKind
                 : width != (timeQuery == VPITimeQuery::Time ? 64u : 32u) ||
                       (flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED)))
          return false;
      } else if (lexicalCall) {
        if (code || !assertionSlots[0].count || sourceOnly)
          return false;
        if (systemCall &&
            (width != 32 || !(flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) ||
             ((flags & 0xff) != TALOS_RT_DESIGN_SEMANTIC_INTEGER &&
              (flags & 0xff) != TALOS_RT_DESIGN_SEMANTIC_INT)))
          return false;
      }
      if (!lexicalCall && !matchProjection && assertionStructure &&
          (!sourceOnly || definitionDefault || code ||
           !assertionSlots[0].count ||
           (!clockingReference && read32(node + 28) != UINT32_MAX &&
            !talos::reflection::validVPIAssertionStructureFlags(uint32_t(kind),
                                                                sourceFlags))))
        return false;
      bool temporal = sourceFlags & talos::reflection::expressionTemporal;
      bool letTemplate =
          sourceOnly && kind == Kind::Operation &&
          sourceFlags == talos::reflection::expressionLetTemplate;
      bool lexicalBound = isLexicalBound(node);
      if (lexicalBound && (definitionDefault || ordinal == 0))
        return false;
      bool zero = isZeroReplicationNode(node);
      if (sourceFlags == talos::reflection::expressionZeroReplication &&
          (!zero || definitionDefault || ordinal == 0))
        return false;
      bool plainOperator =
          sourceOnly && kind == Kind::Operation && !sourceFlags;
      uint32_t firstBound = temporal
                                ? talos::reflection::firstVPITemporalBound(code)
                                : UINT32_MAX;
      if (definitionDefault && kind != Kind::Constant &&
          (kind != Kind::Operation || !sourceOnly ||
           (!talos::reflection::findVPISourceOperator(code) && code != 33 &&
            code != 34)))
        return false;
      if (sourceOnly) {
        using namespace talos::reflection;
        if (assertionStructure || matchProjection || matchAssignment) {
          // Arity and optional sequence strength were checked above.
        } else if (kind == Kind::Constant) {
          if (definitionDefault ||
              (code != 10 && code != vpiOneStepConstant &&
               code != vpiNullConstant) ||
              size || read32(node + 28) != UINT32_MAX)
            return false;
        } else if (kind != Kind::Operation ||
                   (!letTemplate && !lexicalBound && !zero &&
                    !validExpressionSourceFlags(sourceFlags))) {
          return false;
        } else if (temporal) {
          bool strength = sourceFlags & expressionStrengthKnown;
          if (definitionDefault || !validVPITemporalArity(code, size) ||
              (vpiTemporalOperatorHasStrength(code) && !strength) ||
              (strength && !vpiTemporalOperatorHasStrength(code) &&
               !vpiTemporalSequenceOperator(code)))
            return false;
        } else if (lexicalBound) {
          if (!validVPILexicalBoundArity(code, size))
            return false;
        } else if ((!letTemplate && !zero && read32(node + 28) != UINT32_MAX) ||
                   (delayList ? !validVPIPathDelayListArity(size)
                              : !validVPISourceOnlyArity(code, size))) {
          return false;
        }
      } else if (lexicalCall && read32(node + 28) == UINT32_MAX) {
        // The return type is fixed even when formals prevent evaluation.
      } else if (kind == Kind::Constant || lexicalCall) {
        VPIFrozenValue frozen{};
        uint32_t value = read32(node + 28);
        using talos::reflection::FrozenValueKind;
        FrozenValueKind expectedKind =
            !floatingLiteral ? FrozenValueKind::Packed
            : code == talos::reflection::vpiTimeConstant
                ? FrozenValueKind::TimeLiteral
                : FrozenValueKind::RealLiteral;
        bool unbased = talos::reflection::isVPIUnbasedLiteralCode(code);
        if ((!lexicalCall &&
             (size || (!floatingLiteral && !unbased &&
                       code != talos::reflection::vpiIntegerConstant &&
                       code != talos::reflection::vpiStringConstant))) ||
            !expressionFrozen(database, value, frozen) ||
            (frozen.kindAndFlags & talos::reflection::frozenValueKindMask) !=
                uint32_t(expectedKind) ||
            frozen.bitWidth != width ||
            bool(flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) !=
                bool(frozen.kindAndFlags &
                     talos::reflection::frozenValueSigned) ||
            bool(flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) !=
                bool(frozen.kindAndFlags &
                     talos::reflection::frozenValueFourState))
          return false;
        auto &referenceFlags = frozenReferenced[value];
        if (unbased) {
          uint32_t expected = talos::reflection::vpiUnbasedLiteralPlanes(
              code, (flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) &&
                        !(flags & TALOS_RT_DESIGN_SEMANTIC_PROJECTED));
          // Bit zero tracks use. The other bits memoize validated fill
          // patterns on the shared, interned packed value.
          uint8_t checked = uint8_t(1u << (1 + expected));
          if (!(referenceFlags & checked)) {
            uint64_t bytes = (width - 1) / 8 + 1;
            if (bytes > UINT64_MAX / 2 || frozen.payloadSize != 2 * bytes)
              return false;
            uint8_t lastMask = uint8_t((1u << ((width - 1) % 8 + 1)) - 1);
            for (unsigned bank = 0; bank != 2; ++bank) {
              const uint8_t *plane = frozen.payload + bank * bytes;
              bool set = (expected >> bank) & 1;
              if (!std::all_of(plane, plane + bytes - 1,
                               [set](uint8_t byte) {
                                 return byte == (set ? 255 : 0);
                               }) ||
                  plane[bytes - 1] != (set ? lastMask : 0))
                return false;
            }
            referenceFlags |= checked;
          }
        }
        referenceFlags |= 1;
      } else {
        if (!minTypMax && read32(node + 28) != UINT32_MAX)
          return false;
        if (kind == Kind::Operation) {
          if (code == 33 || code == 34) {
            if (size < (code == 34 ? 2u : 1u) ||
                (flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED))
              return false;
          } else {
            auto descriptor = talos::reflection::findVPISourceOperator(code);
            if (!descriptor || size != descriptor->arity ||
                talos::reflection::integralOperatorRule(code) ==
                    talos::reflection::VPIIntegralOperatorRule::Unsupported)
              return false;
          }
        } else if (kind == Kind::VarSelect) {
          if (code || size < 2)
            return false;
        } else if (talos::reflection::isVPIExpressionMember(uint32_t(kind),
                                                            code)) {
          if (size != 1)
            return false;
        } else if (flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED)
          return false;
        else if (talos::reflection::isVPIBitSelection(uint32_t(kind))) {
          if (code || size != 2 || width != 1)
            return false;
        } else if (kind == Kind::PartSelect) {
          if (code || size != 3)
            return false;
        } else if (kind == Kind::IndexedPartSelect) {
          if ((code != 1 && code != 2) || size != 3)
            return false;
        } else
          return false;
      }
      auto readOperand = [&](uint32_t child) {
        return read32(database.data + database.expressionOperands +
                      (nextOperand + start + child) * kExpressionOperandSize);
      };
      using Bound = talos::reflection::VPITemporalBound;
      auto symbolic = [&](uint32_t operand) -> Bound {
        if (symbolicBoundTemplates.empty())
          symbolicBoundTemplates.resize(database.expressionTemplateCount);
        symbolicBoundTemplates[index] = true;
        // Compare exact leaf identities after applying the root's bindings.
        return {Bound::Symbolic, operand};
      };
      auto readBound = [&](uint32_t child) -> Bound {
        uint32_t operand = readOperand(child);
        if (operand & kExpressionOperandLeafFlag) {
          uint32_t leafIndex = operand & ~kExpressionOperandLeafFlag;
          if (definitionDefault || leafIndex >= leaves)
            return {};
          const uint8_t *shape =
              database.data + database.expressionLeafShapes +
              (nextShape + leafIndex) * kExpressionLeafShapeSize;
          return isBoundFormalType(read16(shape + 4), read32(shape))
                     ? symbolic(operand)
                     : Bound{};
        }
        const uint8_t *bound = expressionNode(database, recipe, operand);
        if (!bound)
          return {};
        bool knownCall =
            talos::reflection::isVPILexicalFunctionCall(read16(bound)) &&
            read32(bound + 28) != UINT32_MAX;
        if (isLexicalBound(bound)) {
          auto marked = symbolic(operand);
          if (!knownCall)
            return marked;
        }
        if (read16(bound) != uint16_t(Kind::Constant) && !knownCall)
          return {};
        if (read32(bound + 4) == UINT32_MAX)
          return {Bound::Unbounded};
        VPIFrozenValue value{};
        if (!expressionFrozen(database, read32(bound + 28), value) ||
            !value.bitWidth || (!knownCall && value.bitWidth > 64))
          return {};
        uint64_t result = 0;
        uint64_t bytes = (value.bitWidth + 7) / 8;
        if (value.payloadSize != bytes * 2)
          return {};
        for (uint64_t byte = 0; byte != bytes; ++byte) {
          if (value.payload[bytes + byte])
            return {};
          if (byte < sizeof(result))
            result |= uint64_t{value.payload[byte]} << (8 * byte);
          else if (value.payload[byte])
            return {};
        }
        if (result > INT64_MAX ||
            ((value.kindAndFlags & talos::reflection::frozenValueSigned) &&
             value.bitWidth <= 64 && (result >> (value.bitWidth - 1))))
          return {};
        return {Bound::Finite, result};
      };
      if (temporal &&
          !talos::reflection::validVPITemporalBounds(
              code, size, sourceFlags & talos::reflection::expressionStrong,
              readBound))
        return false;
      bool seenDefault = false;
      bool positiveReplicationData = false;
      bool typeQuery = false;
      for (uint32_t child = 0; child != size; ++child) {
        uint32_t operand = readOperand(child);
        uint32_t childKind = 0;
        const uint8_t *childNode = nullptr;
        bool zeroChild = false;
        if (operand & kExpressionOperandLeafFlag) {
          uint32_t leafIndex = operand & ~kExpressionOperandLeafFlag;
          if (leafIndex >= leaves || leafUsed[leafIndex]++)
            return false;
          const uint8_t *shape =
              database.data + database.expressionLeafShapes +
              (nextShape + leafIndex) * kExpressionLeafShapeSize;
          uint64_t childWidth = 0;
          uint32_t childFlags = 0;
          uint32_t semantic = read32(shape);
          childKind = read16(shape + 4);
          if (systemCall && child == 0) {
            uint64_t callScope = 0;
            uint32_t scopeKind = 0;
            auto name = lexicalSystemFunction(database, shape);
            uint32_t spellingOffset = read32(shape + 8);
            if (name.empty() || !spellingOffset ||
                database.data[database.strings + spellingOffset - 1] != 0 ||
                read16(shape + 6) ||
                !lexicalCallScope(database, semantic, callScope, scopeKind) ||
                talos::reflection::vpiTimeQuery(name) != timeQuery)
              return false;
            std::string_view spelling;
            if (!getString(database, database.strings + spellingOffset,
                           spelling) ||
                std::any_of(spelling.begin(), spelling.end(),
                            [](unsigned char byte) {
                              return byte < 32 || byte == 127;
                            }))
              return false;
            typeQuery = name == "$bits";
            continue; // Private spelling and scope, not an argument.
          }
          if (talos::reflection::isVPIAssertionFormal(childKind) &&
              semantic < database.semanticTypeCount) {
            uint32_t kind = read32(database.data + database.semanticTypes +
                                   uint64_t{semantic} * kSemanticTypeSize) &
                            0xff;
            if ((kind == TALOS_RT_DESIGN_SEMANTIC_PROPERTY &&
                 ((matchProjection && child == 0) ||
                  (temporal &&
                   talos::reflection::vpiTemporalOperandRequiresSequence(
                       code, child)))) ||
                (temporal && kind == TALOS_RT_DESIGN_SEMANTIC_SEQUENCE &&
                 talos::reflection::vpiTemporalOperandExcludesSequenceFormal(
                     code, child)))
              return false;
          }
          uint32_t declaration = uint32_t(
              talos::reflection::vpiInvocationDeclaration(uint32_t(kind)));
          bool invocationDecl =
              declaration && child == 0 && childKind == declaration;
          bool matchCall = matchProjection && child != 0 &&
                           talos::reflection::isVPIMatchCall(childKind);
          bool sequenceArgument =
              kind == Kind::SequenceInst && child != 0 &&
              talos::reflection::isVPIVariableOrNetDeclaration(childKind);
          bool clockExpression =
              assertionStructure &&
              talos::reflection::isVPIClockExpressionSlot(
                  uint32_t(kind),
                  assertionSlots[child >= assertionSlots[1].first].selector);
          bool clockDeclaration =
              kind == Kind::EventControl &&
              talos::reflection::isVPIVariableOrNetDeclaration(childKind);
          bool eventSlot =
              sequenceArgument || clockExpression ||
              (plainOperator &&
               talos::reflection::vpiClockOperandPermitsEvent(code, child));
          bool valid = false;
          if (lexicalCall && child == 0) {
            uint64_t callScope = 0;
            uint32_t scopeKind = 0;
            valid = invocationDecl &&
                    lexicalCallScope(database, semantic, callScope, scopeKind);
          } else if (clockingReference) {
            valid = kind == Kind::ClockingBlock &&
                    childKind == uint32_t(Kind::VirtualInterfaceVar) &&
                    semantic < database.semanticTypeCount &&
                    (read32(database.data + database.semanticTypes +
                            uint64_t{semantic} * kSemanticTypeSize) &
                     0xff) == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE;
          } else if (invocationDecl || matchCall)
            valid = semantic == UINT32_MAX;
          else if (lexicalBound)
            valid =
                isBoundFormalType(childKind, semantic) ||
                (typeQuery && semantic < database.semanticTypeCount &&
                 talos::reflection::isVPIVariableOrNetDeclaration(childKind)) ||
                (talos::reflection::isVPIConstantDeclaration(childKind) &&
                 expressionIntegral(database, semantic, childWidth, childFlags,
                                    /*allowPackedConstants=*/true));
          else if ((letTemplate &&
                    childKind == uint32_t(Kind::SeqFormalDecl)) ||
                   ((temporal || (matchProjection && child == 0)) &&
                    talos::reflection::isVPIAssertionFormal(childKind)))
            valid =
                semantic == UINT32_MAX || semantic < database.semanticTypeCount;
          else if (letTemplate)
            valid = semantic < database.semanticTypeCount;
          else if (childKind == uint32_t(Kind::NamedEvent))
            valid = eventSlot && semantic < database.semanticTypeCount &&
                    (read32(database.data + database.semanticTypes +
                            uint64_t{semantic} * kSemanticTypeSize) &
                     0xff) == TALOS_RT_DESIGN_SEMANTIC_EVENT;
          else if ((minTypMax || realArithmetic || delayList) &&
                   expressionFloatingKind(database, semantic))
            valid = true;
          else if (child == 0 && (kind == Kind::VarSelect ||
                                  talos::reflection::isVPIExpressionMember(
                                      uint32_t(kind), code)))
            valid = semantic < database.semanticTypeCount;
          else if (clockDeclaration)
            valid = expressionSingular(database, semantic);
          else if (sequenceArgument || (matchProjection && child == 0))
            valid = semantic < database.semanticTypeCount;
          else if (definitionDefault)
            valid = semantic == UINT32_MAX && sourceOnly &&
                    childKind == uint32_t(Kind::Parameter);
          else
            valid =
                expressionIntegral(database, semantic, childWidth, childFlags);
          if (read16(shape + 6) || !valid)
            return false;
          uint32_t name = read32(shape + 8);
          bool callee = lexicalCall && child == 0;
          if (callee && (!invocationDecl || name == UINT32_MAX))
            return false;
          if (name != UINT32_MAX) {
            std::string_view identifier;
            uint64_t offset = database.strings + name;
            if (matchCall || !getString(database, offset, identifier) ||
                identifier.empty() ||
                (callee && (!name || database.data[offset - 1] != 0)) ||
                std::any_of(identifier.begin(), identifier.end(),
                            [callee](unsigned char byte) {
                              return byte < 32 || (!callee && byte == ' ') ||
                                     byte == 127;
                            }))
              return false;
          }
        } else {
          if ((lexicalCall && child == 0) || operand <= ordinal ||
              operand >= count || owned[operand]++)
            return false;
          childNode = expressionNode(database, recipe, operand);
          zeroChild = isZeroReplicationNode(childNode);
          if (zeroChild && ((sourceOnly && !zero) ||
                            !talos::reflection::isVPIConcatenationDataOperand(
                                uint32_t(kind), code, child)))
            return false;
          if (zero && !zeroChild && read32(childNode + 4) == UINT32_MAX)
            return false;
          bool oneStep =
              read16(childNode) == uint16_t(Kind::Constant) &&
              read16(childNode + 2) == talos::reflection::vpiOneStepConstant;
          if ((oneStep && kind != Kind::DelayControl) ||
              (expressionFloatingKind(database, read32(childNode + 4)) &&
               kind != Kind::DelayControl && !letTemplate && !minTypMax &&
               !realArithmetic && !delayList && !definitionDefault &&
               !(matchProjection && child == 0)))
            return false;
          if (!zeroChild && read32(childNode + 4) == UINT32_MAX &&
              ((!sourceOnly && !lexicalCall) ||
               (read16(childNode) == uint16_t(Kind::Constant) &&
                child < firstBound && !oneStep &&
                read32(childNode + 28) !=
                    talos::reflection::expressionMatchProjection &&
                !(kind == Kind::SequenceInst && child != 0))))
            return false;
          childKind = read16(childNode);
          if (!lexicalBound && childKind == uint32_t(Kind::Constant) &&
              read32(childNode + 4) < database.semanticTypeCount) {
            const uint8_t *type =
                database.data + database.semanticTypes +
                uint64_t{read32(childNode + 4)} * kSemanticTypeSize;
            if ((read32(type) & 0xff) == TALOS_RT_DESIGN_SEMANTIC_ENUM &&
                read32(type + 16) != UINT32_MAX)
              return false;
          }
          bool boundChild = isLexicalBound(childNode);
          if (boundChild &&
              !(lexicalBound || (temporal && child >= firstBound)))
            return false;
          if (lexicalBound && childNode && !boundChild &&
              (childKind != uint32_t(Kind::Constant) ||
               read32(childNode + 4) == UINT32_MAX ||
               expressionFloatingKind(database, read32(childNode + 4))))
            return false;
          if (clockingReference &&
              (kind != Kind::NamedEvent ||
               childKind != uint32_t(Kind::ClockingBlock) ||
               read32(childNode + 28) != read32(node + 28)))
            return false;
        }
        if (zero && child != 0 && !zeroChild)
          positiveReplicationData = true;
        uint32_t selector =
            kind == Kind::Operation ? uint32_t(Rel::OperandRel)
            : child == 0            ? uint32_t(Rel::ParentRel)
            : (kind == Kind::VarSelect ||
               talos::reflection::isVPIBitSelection(uint32_t(kind)))
                ? uint32_t(Rel::IndexRel)
            : child == 1
                ? uint32_t(kind == Kind::PartSelect ? Rel::LeftRangeRel
                                                    : Rel::BaseExprRel)
                : uint32_t(kind == Kind::PartSelect ? Rel::RightRangeRel
                                                    : Rel::WidthExprRel);
        auto mode = kind == Kind::Operation ? Mode::Iterate : Mode::Handle;
        if (matchProjection) {
          if (child == 0) {
            if (childKind != uint32_t(kind) ||
                (childNode && !isClockingReferenceNode(childNode) &&
                 read32(childNode + 4) == UINT32_MAX &&
                 read32(childNode + 28) ==
                     talos::reflection::expressionMatchProjection) ||
                (childNode && std::binary_search(attributeTargets.begin(),
                                                 attributeTargets.end(),
                                                 std::pair{index, operand})))
              return false;
            continue; // The subject edge is private.
          }
          if (childNode ? !talos::reflection::isVPIMatchAssignment(childKind)
                        : !talos::reflection::isVPIMatchCall(childKind))
            return false;
          selector = uint32_t(Rel::MatchItemRel);
          mode = Mode::Iterate;
        } else if (talos::reflection::isVPIMatchAssignment(childKind)) {
          return false;
        } else if (matchAssignment) {
          if (childNode && read32(childNode + 4) == UINT32_MAX)
            return false;
          selector = uint32_t(child ? Rel::RhsRel : Rel::LhsRel);
        } else if (assertionStructure) {
          auto slot = assertionSlots[child >= assertionSlots[1].first +
                                                  unsigned(systemCall)];
          selector = slot.selector;
          mode = slot.iterate ? Mode::Iterate : Mode::Handle;
          if (selector == uint32_t(Kind::CasePropertyItem) &&
              (!childNode || (read32(childNode + 12) == 1 &&
                              std::exchange(seenDefault, true))))
            return false;
          if (kind == Kind::MulticlockSequenceExpr &&
              (!childNode ||
               (child == 0 && read32(childNode + 28) != UINT32_MAX)))
            return false;
        }
        if ((assertionStructure || plainOperator) && childNode &&
            read32(childNode + 4) == UINT32_MAX) {
          bool clockExpression = talos::reflection::isVPIClockExpressionSlot(
              uint32_t(kind), selector);
          bool eventSlot =
              clockExpression ||
              (plainOperator &&
               talos::reflection::vpiClockOperandPermitsEvent(code, child));
          if ((plainOperator || clockExpression ||
               talos::reflection::isVPIAssertionValueControlSlot(uint32_t(kind),
                                                                 selector)) &&
              !talos::reflection::isVPISourceControlOperand(
                  childKind, read16(childNode + 2),
                  !isClockingReferenceNode(childNode) &&
                      read32(childNode + 28) != UINT32_MAX,
                  eventSlot))
            return false;
        }
        const auto *edge =
            talos::reflection::findVPITraversal(uint32_t(kind), selector, mode);
        bool formalMatchItem =
            matchProjection &&
            talos::reflection::isVPIFormalMatchItemSlot(
                uint32_t(kind), selector, mode == Mode::Iterate, childKind);
        bool formalOperand =
            !definitionDefault &&
            (childNode ? talos::reflection::isVPIFormalMatchProjectionSlot(
                             uint32_t(kind), selector, mode == Mode::Iterate,
                             childKind, code, sourceFlags, child)
                       : talos::reflection::isVPIAssertionFormalOperandSlot(
                             uint32_t(kind), selector, mode == Mode::Iterate,
                             childKind));
        if (!formalMatchItem &&
            (!edge ||
             !(talos::reflection::vpiObjectSetContains(edge->targets,
                                                       childKind) ||
               formalOperand ||
               (letTemplate && talos::reflection::isVPILetFormalSlot(
                                   uint32_t(kind), selector,
                                   mode == Mode::Iterate, childKind)))))
          return false;
      }
      if (zero && !positiveReplicationData)
        return false;
    }
    if (nextLocalOperand != operands ||
        std::find(owned.begin(), owned.end(), 0) != owned.end() ||
        std::find(leafUsed.begin(), leafUsed.end(), 0) != leafUsed.end())
      return false;
    std::string key(reinterpret_cast<const char *>(recipe), 4);
    key.append(reinterpret_cast<const char *>(recipe + 8), 4);
    key.append(reinterpret_cast<const char *>(recipe + 16), 8);
    key.append(reinterpret_cast<const char *>(database.data +
                                              database.expressionNodes +
                                              nextNode * kExpressionNodeSize),
               size_t(count) * kExpressionNodeSize);
    key.append(reinterpret_cast<const char *>(
                   database.data + database.expressionOperands +
                   nextOperand * kExpressionOperandSize),
               size_t(operands) * kExpressionOperandSize);
    key.append(reinterpret_cast<const char *>(
                   database.data + database.expressionLeafShapes +
                   nextShape * kExpressionLeafShapeSize),
               size_t(leaves) * kExpressionLeafShapeSize);
    if (!definitionDefault && !templateKeys.insert(std::move(key)).second)
      return false;
    nextNode += count;
    nextOperand += operands;
    nextShape += leaves;
  }
  if (nextNode != database.expressionNodeCount ||
      nextOperand != database.expressionOperandCount ||
      nextShape != database.expressionLeafShapeCount)
    return false;
  std::tuple<uint32_t, uint16_t, uint16_t, uint32_t> previous{};
  uint64_t expectedPropertyArguments = 0;
  std::unordered_map<uint32_t, uint64_t> invocationFormalCounts;
  for (uint32_t index = 0; index != database.expressionRootBindingCount;
       ++index) {
    const uint8_t *root = expressionRoot(database, index),
                  *recipe = expressionTemplate(database, root);
    auto key = std::make_tuple(read32(root), read16(root + 12),
                               read16(root + 14), read32(root + 16));
    uint32_t scope = 0, ownerKind = 0;
    uint64_t owner = 0;
    bool definitionDefault = isDefinitionDefault(root);
    bool concreteType = isConcreteTypeDefault(root);
    uint16_t mode = read16(root + 14) &
                    ~(talos::reflection::expressionRootDefinitionMember |
                      talos::reflection::expressionRootConcreteTypeDefault);
    bool iterate = mode == uint16_t(Mode::Iterate);
    uint32_t ownerDefinition = UINT32_MAX;
    if (definitionDefault) {
      uint32_t memberIndex = read32(root);
      if (memberIndex >= database.definitionMemberCount)
        return false;
      const uint8_t *member = database.data + database.definitionMembers +
                              uint64_t{memberIndex} * kDefinitionMemberSize;
      ownerKind = read16(member + 16);
      ownerDefinition = memberDefinitions[memberIndex];
      if ((ownerKind != uint32_t(Kind::Parameter) &&
           ownerKind != uint32_t(Kind::TypeParameter) &&
           ownerKind != uint32_t(Kind::ParamAssign)) ||
          !(read16(member + 18) & kDefinitionParameterOriginalDefault) ||
          (read16(member + 18) & kDefinitionParameterDefaultUnavailable) ||
          mode != uint16_t(Mode::Handle) ||
          read16(root + 12) != definitionSourceSelector(member))
        return false;
    }
    bool sameGroup = index && std::get<0>(key) == std::get<0>(previous) &&
                     std::get<1>(key) == std::get<1>(previous) &&
                     std::get<2>(key) == std::get<2>(previous);
    uint64_t expectedOrdinal =
        sameGroup ? uint64_t(std::get<3>(previous)) + 1 : 0;
    if ((index && key <= previous) || mode > uint16_t(Mode::Iterate) ||
        (!concreteType && read32(root + 16) != expectedOrdinal) ||
        (!iterate && sameGroup) ||
        (!definitionDefault &&
         !expressionContext(database, root, scope, &ownerKind, &owner)))
      return false;
    bool timingCheckArgument = ownerKind == uint32_t(Kind::Tchk) &&
                               read16(root + 12) == uint16_t(Rel::ExprRel);
    bool orderedArgument = timingCheckArgument ||
                           ((ownerKind == uint32_t(Kind::FuncCall) ||
                             ownerKind == uint32_t(Kind::TaskCall) ||
                             ownerKind == uint32_t(Kind::SysTaskCall) ||
                             ownerKind == uint32_t(Kind::PropertyInst)) &&
                            read16(root + 12) == uint16_t(Rel::ArgumentRel));
    if (timingCheckArgument &&
        (!iterate || !isStaticObjectOffset(database, owner)))
      return false;
    uint16_t checkFlags =
        timingCheckArgument ? read16(database.data + owner + 30) : 0;
    if (timingCheckArgument) {
      auto *layout = talos::reflection::vpiTimingCheckLayout(
          checkFlags & talos::reflection::timingCheckTypeMask);
      if (!layout ||
          (checkFlags & talos::reflection::timingCheckArgumentsUnavailable) ||
          expectedOrdinal >=
              layout->arguments - layout->firstLimit -
                  talos::reflection::vpiTimingCheckLimitCount(checkFlags))
        return false;
    }
    if (iterate && !orderedArgument &&
        (ownerKind != uint32_t(Kind::CaseItem) ||
         read16(root + 12) != uint16_t(Rel::ExprRel)))
      return false;
    if (iterate && orderedArgument &&
        ownerKind == uint32_t(Kind::PropertyInst)) {
      if (!sameGroup) {
        auto expected = propertyFormalCount(database, read32(root));
        if (!expected)
          return false;
        expectedPropertyArguments = *expected;
      }
      const uint8_t *next = index + 1 < database.expressionRootBindingCount
                                ? expressionRoot(database, index + 1)
                                : nullptr;
      bool last = !next || read32(next) != read32(root) ||
                  read16(next + 12) != read16(root + 12) ||
                  read16(next + 14) != read16(root + 14);
      if (last && expectedOrdinal + 1 != expectedPropertyArguments)
        return false;
    }
    previous = key;
    const auto *edge = talos::reflection::findVPITraversal(
        ownerKind, read16(root + 12), iterate ? Mode::Iterate : Mode::Handle);
    // A modport io decl has no definition binding that would give its
    // expression.
    bool staticMemberExpression =
        edge && !definitionDefault &&
        edge->automaticRelation ==
            talos::reflection::VPIAutomaticRelation::DefinitionMemberExpr &&
        isStaticObjectOffset(database, owner);
    if (!edge || edge->statementContainment ||
        (edge->automaticRelation !=
             talos::reflection::VPIAutomaticRelation::None &&
         !staticMemberExpression))
      return false;
    if (concreteType) {
      uint32_t publicKind = 0;
      uint32_t file = read32(root + 8), line = read32(root + 16);
      std::string_view filename;
      if (!definitionDefault ||
          definitionSourceKind(database.data + database.definitionMembers +
                               uint64_t{read32(root)} *
                                   kDefinitionMemberSize) !=
              uint32_t(Kind::TypeParameter) ||
          !originalBuiltinTypeDefault(database, read32(root + 4), publicKind) ||
          !talos::reflection::vpiObjectSetContains(edge->targets, publicKind) ||
          (file == UINT32_MAX
               ? line != 0
               : !line || line > INT32_MAX ||
                     !getString(database, database.strings + file, filename) ||
                     filename.empty()))
        return false;
      continue;
    }
    if (definitionDefault &&
        definitionSourceKind(database.data + database.definitionMembers +
                             uint64_t{read32(root)} * kDefinitionMemberSize) ==
            uint32_t(Kind::TypeParameter) &&
        recipe)
      return false;
    auto table = talos::reflection::unpackTableIndexKind(read32(root));
    bool assertionClock =
        read16(root + 12) == uint16_t(Rel::ClockingEventRel) &&
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::ConcurrentAssertionObjects,
            ownerKind);
    uint16_t selector = read16(root + 12);
    bool clockingEvent = ownerKind == uint32_t(Kind::ClockingBlock) &&
                         selector == uint16_t(Rel::ClockingEventRel);
    bool clockingSkew =
        talos::reflection::isVPIClockingSkewSlot(ownerKind, selector);
    bool delayControl =
        talos::reflection::vpiSkewUsesDelayControl(ownerKind, selector);
    bool proceduralDelay = table == talos::reflection::TableKind::Statement &&
                           ownerKind == uint32_t(Kind::DelayControl) &&
                           selector == uint16_t(Rel::DelayRel);
    bool pathDelay = table == talos::reflection::TableKind::StaticObject &&
                     ownerKind == uint32_t(Kind::ModPath) &&
                     selector == uint16_t(Rel::DelayRel);
    bool primitiveDelay =
        (table == talos::reflection::TableKind::Object ||
         table == talos::reflection::TableKind::StaticObject) &&
        selector == uint16_t(Rel::DelayRel) &&
        talos::reflection::isVPIPrimitiveDelayOwner(ownerKind);
    bool timingCheckDelay =
        table == talos::reflection::TableKind::StaticObject &&
        ownerKind == uint32_t(Kind::Tchk) &&
        selector == uint16_t(Rel::DelayRel);
    bool timingCheckEvent =
        table == talos::reflection::TableKind::StaticObject &&
        ownerKind == uint32_t(Kind::TchkTerm) &&
        (selector == uint16_t(Rel::ExprRel) ||
         selector == uint16_t(Rel::ConditionRel));
    if (clockingSkew && ownerKind == uint32_t(Kind::ClockingIODecl)) {
      uint32_t direction = talos::reflection::decodeAssertionFormalDirection(
          read16(database.data + owner + 30));
      if (!(direction & (selector == uint16_t(Rel::InputSkewRel) ? 1 : 2)))
        return false;
    }
    if (ownerKind == uint32_t(Kind::SeqFormalDecl) &&
        selector == uint16_t(Rel::ExprRel) &&
        !sequenceFormalAllowsDefault(database, owner))
      return false;
    bool propertyExpression = (ownerKind == uint32_t(Kind::PropertySpec) &&
                               (selector == uint16_t(Rel::ClockingEventRel) ||
                                selector == uint16_t(Kind::PropertyExpr))) ||
                              ((ownerKind == uint32_t(Kind::PropertySpec) ||
                                ownerKind == uint32_t(Kind::PropertyInst)) &&
                               selector == uint16_t(Rel::DisableConditionRel));
    bool pathExpression = table == talos::reflection::TableKind::StaticObject &&
                          ((ownerKind == uint32_t(Kind::ModPath) &&
                            selector == uint16_t(Rel::ConditionRel) &&
                            !talos::reflection::modulePathProperty(
                                71, read16(database.data + owner + 30))) ||
                           (ownerKind == uint32_t(Kind::PathTerm) &&
                            selector == uint16_t(Rel::ExprRel)));
    bool variableInitializer =
        table == talos::reflection::TableKind::Object &&
        recordKind(database.data + owner) == TALOS_RT_DESIGN_RECORD_STORAGE &&
        selector == uint16_t(Rel::ExprRel);
    bool defparam = table == talos::reflection::TableKind::StaticObject &&
                    ownerKind == uint32_t(Kind::DefParam);
    bool defparamLhs = defparam && selector == uint16_t(Rel::LhsRel);
    bool defparamRhs = defparam && selector == uint16_t(Rel::RhsRel);
    if (!definitionDefault &&
        table != talos::reflection::TableKind::Statement &&
        ownerKind != uint32_t(Kind::Port) &&
        ownerKind != uint32_t(Kind::PrimTerm) && !orderedArgument &&
        !assertionClock && !clockingEvent && !clockingSkew &&
        !propertyExpression && !pathExpression && !pathDelay &&
        !timingCheckDelay && !primitiveDelay && !timingCheckEvent &&
        !variableInitializer && !defparamLhs && !defparamRhs &&
        !(table == talos::reflection::TableKind::StaticObject &&
          ownerKind == uint32_t(Kind::IODecl) &&
          selector == uint16_t(Rel::ExprRel)) &&
        !((talos::reflection::isVPIAssertionFormal(ownerKind) ||
           ownerKind == uint32_t(Kind::SequenceDecl) ||
           ownerKind == uint32_t(Kind::LetDecl) ||
           ownerKind == uint32_t(Kind::ClockingIODecl)) &&
          selector == uint16_t(Rel::ExprRel)))
      return false;
    uint32_t ownerIndex = talos::reflection::unpackTableIndex(read32(root));
    uint64_t physical = lowerBoundRelation(database, table, ownerIndex,
                                           read16(root + 12), iterate);
    if (!definitionDefault && physical < database.relationCount &&
        relationMatches(relationAt(database, physical), table, ownerIndex,
                        read16(root + 12), iterate))
      return false;
    uint32_t count = recipe ? read32(recipe + 20) : 1;
    uint32_t first = read32(root + 8);
    if (uint64_t{first} + count > database.expressionLeafCount)
      return false;
    if (recipe) {
      templatesUsed[read32(root + 4)] = 1;
      uint32_t definition = UINT32_MAX, specialization = 0;
      if (definitionDefault)
        definition = ownerDefinition;
      else
        findDefinitionBinding(database, scope, definition, specialization);
      if (!definitionDefault &&
          defaultTemplateOwner[read32(root + 4)] != UINT32_MAX)
        return false;
      if (read32(recipe) != definition)
        return false;
    } else if (read32(root + 4) != UINT32_MAX)
      return false;
    bool letScope = !definitionDefault && selector == uint16_t(Rel::ExprRel) &&
                    (ownerKind == uint32_t(Kind::LetDecl) ||
                     ownerKind == uint32_t(Kind::SeqFormalDecl));
    bool assertionScope =
        !definitionDefault && !iterate &&
        ((ownerKind == uint32_t(Kind::SequenceDecl) &&
          selector == uint16_t(Rel::ExprRel)) ||
         (ownerKind == uint32_t(Kind::PropertySpec) && propertyExpression));
    bool assertionBody =
        !definitionDefault &&
        talos::reflection::isVPIAssertionBodySlot(ownerKind, selector, iterate);
    bool letTemplateRoot =
        recipe &&
        read16(expressionNode(database, recipe, 0)) ==
            uint16_t(Kind::Operation) &&
        read32(expressionNode(database, recipe, 0) + 4) == UINT32_MAX &&
        read32(expressionNode(database, recipe, 0) + 28) ==
            talos::reflection::expressionLetTemplate;
    if (letTemplateRoot && !letScope)
      return false;
    if (letTemplateRoot && ownerKind == uint32_t(Kind::SeqFormalDecl))
      letFormalProofs.emplace_back(read32(root), UINT32_MAX);
    std::optional<uint32_t> callScope;
    for (uint32_t leafIndex = 0; leafIndex != count; ++leafIndex) {
      ExpressionLeafInfo leaf;
      if (leavesUsed[first + leafIndex]++)
        return false;
      if (definitionDefault) {
        uint32_t target =
            read32(database.data + database.expressionLeaves +
                   uint64_t{first + leafIndex} * kExpressionLeafSize);
        if (target >= read32(root) ||
            target >= database.definitionMemberCount ||
            memberDefinitions[target] != ownerDefinition)
          return false;
        const uint8_t *member = database.data + database.definitionMembers +
                                uint64_t{target} * kDefinitionMemberSize;
        leaf.kind = read16(member + 16);
        leaf.semantic = UINT32_MAX;
        if (leaf.kind != definitionSourceKind(
                             database.data + database.definitionMembers +
                             uint64_t{read32(root)} * kDefinitionMemberSize))
          return false;
        if (recipe) {
          const uint8_t *shape = database.data + database.expressionLeafShapes +
                                 (uint64_t{read32(recipe + 24)} + leafIndex) *
                                     kExpressionLeafShapeSize;
          if (read32(shape + 8) != read32(member))
            return false;
        }
      } else if (!expressionLeaf(database, root, leafIndex, leaf)) {
        return false;
      }
      if (defparamLhs && (recipe || leaf.kind != uint32_t(Kind::Parameter)))
        return false;
      using Set = talos::reflection::VPIObjectSetID;
      if ((talos::reflection::vpiObjectSetContains(Set::InstanceObjects,
                                                   leaf.kind) ||
           talos::reflection::vpiObjectSetContains(Set::InstanceArrayObjects,
                                                   leaf.kind)) &&
          (recipe || ownerKind != uint32_t(Kind::SysTaskCall) ||
           selector != uint16_t(Rel::ArgumentRel) || !iterate))
        return false;
      if (talos::reflection::isVPIAssertionFormal(leaf.kind)) {
        uint32_t formal = 0;
        if (assertionScope) {
          if (!recipe && !assertionBody &&
              leaf.semantic < database.semanticTypeCount) {
            uint32_t kind =
                read32(database.data + database.semanticTypes +
                       uint64_t{leaf.semantic} * kSemanticTypeSize) &
                0xff;
            if (kind == TALOS_RT_DESIGN_SEMANTIC_PROPERTY ||
                (kind == TALOS_RT_DESIGN_SEMANTIC_SEQUENCE &&
                 selector == uint16_t(Rel::DisableConditionRel)))
              return false;
          }
          assertionLexicalUses.emplace_back(owner, leaf.cursor);
        } else if (leaf.kind != uint32_t(Kind::SeqFormalDecl) || !letScope ||
                   (recipe && !letTemplateRoot) ||
                   !packedObjectReferenceForCursor(database, leaf.cursor,
                                                   formal)) {
          return false;
        } else {
          letFormalProofs.emplace_back(read32(root), formal);
        }
      }
      if ((pathDelay || timingCheckDelay) &&
          leaf.kind == uint32_t(Kind::SpecParam) &&
          (!isStaticObjectOffset(database, leaf.cursor) ||
           read32(database.data + leaf.cursor + 8) != scope ||
           leaf.semantic >= database.semanticTypeCount ||
           (read32(database.data + database.semanticTypes +
                   uint64_t{leaf.semantic} * kSemanticTypeSize) &
            0xff) == TALOS_RT_DESIGN_SEMANTIC_STRING))
        return false;
      uint32_t encoded =
          read32(database.data + database.expressionLeaves +
                 uint64_t{first + leafIndex} * kExpressionLeafSize);
      if (encoded >> 30 == 2)
        boundUsed[encoded & ((UINT32_C(1) << 30) - 1)] = 1;
      // A call leaf is a match item (16.11) of a projection, or a typed
      // function call operand (37.59). Either is a call in the same scope.
      if (talos::reflection::isVPIMatchCall(leaf.kind) ||
          talos::reflection::isVPIFunctionCall(leaf.kind)) {
        uint32_t packed = 0;
        if (!isObjectOffset(database, leaf.cursor) ||
            !packedObjectReferenceForCursor(database, leaf.cursor, packed) ||
            read64(database.data + leaf.cursor + 16) !=
                database.scopes + uint64_t{scope} * kScopeSize)
          return false;
        if (operandCalls.count(packed)) {
          if (leaf.semantic == UINT32_MAX)
            return false;
        } else if (!recipe || !unclaimedMatchCalls.erase(packed)) {
          return false;
        }
      }
      if (recipe) {
        const uint8_t *shape = database.data + database.expressionLeafShapes +
                               (uint64_t{read32(recipe + 24)} + leafIndex) *
                                   kExpressionLeafShapeSize;
        if (leaf.kind != read16(shape + 4))
          return false;
        if (!leaf.kind || leaf.kind == uint32_t(Kind::Function)) {
          uint32_t packedScope = read32(shape);
          using namespace talos::reflection;
          auto timeQuery = vpiTimeQuery(lexicalSystemFunction(database, shape));
          if (timeQuery != VPITimeQuery::None) {
            if (ownerKind != uint32_t(Kind::SysTaskCall) ||
                selector != uint16_t(Rel::ArgumentRel) || !iterate ||
                unpackTableIndexKind(packedScope) != TableKind::Scope ||
                unpackTableIndex(packedScope) != scope)
              return false;
          } else {
            if (!assertionBody || (callScope && *callScope != packedScope))
              return false;
            callScope = packedScope;
          }
        } else if (leaf.semantic != read32(shape)) {
          return false;
        }
      } else if (!talos::reflection::vpiObjectSetContains(edge->targets,
                                                          leaf.kind) &&
                 !(assertionScope &&
                   talos::reflection::isVPIAssertionFormalOperandSlot(
                       ownerKind, selector, iterate, leaf.kind)) &&
                 !(letScope && talos::reflection::isVPILetFormalSlot(
                                   ownerKind, selector, iterate, leaf.kind)))
        return false;
      if (!recipe && (pathDelay || timingCheckDelay || primitiveDelay) &&
          (!talos::reflection::isVPIConstantDeclaration(leaf.kind) ||
           (timingCheckDelay && talos::reflection::vpiTimingCheckLimitCount(
                                    read16(database.data + owner + 30)) != 1)))
        return false;
      if (!recipe && timingCheckArgument &&
          (leaf.kind == uint32_t(Kind::TchkTerm) ||
           ((checkFlags & talos::reflection::timingCheckHasNotifier) &&
            expectedOrdinal ==
                talos::reflection::vpiTimingCheckNotifierOrdinal(checkFlags) &&
            !talos::reflection::vpiObjectSetContains(
                talos::reflection::VPIObjectSetID::DataVariableObjects,
                leaf.kind))))
        return false;
      if (!recipe && clockingSkew) {
        VPIFrozenValue value{};
        if (delayControl ||
            !talos::reflection::isVPIConstantDeclaration(leaf.kind) ||
            !frozenExpressionLeaf(database, leaf.cursor, value) ||
            !validClockingDelayLiteral(value))
          return false;
      }
    }
    if (callScope)
      lexicalCallScopes.emplace_back(owner, *callScope);
    if (ownerKind == uint32_t(Kind::PathTerm) ||
        (ownerKind == uint32_t(Kind::TchkTerm) &&
         selector == uint16_t(Rel::ExprRel))) {
      using namespace talos::reflection;
      uint32_t operand = recipe ? 0 : kExpressionOperandLeafFlag;
      while (!(operand & kExpressionOperandLeafFlag)) {
        const uint8_t *node = expressionNode(database, recipe, operand);
        uint32_t kind = read16(node);
        if (kind != uint32_t(Kind::PartSelect) &&
            kind != uint32_t(Kind::IndexedPartSelect) &&
            !isVPIBitSelection(kind))
          break;
        const uint8_t *operands =
            database.data + database.expressionOperands +
            (uint64_t{read32(recipe + 12)} + read32(node + 8)) *
                kExpressionOperandSize;
        bool constant = true;
        for (uint32_t child = 1; child != read32(node + 12); ++child)
          constant &= expressionOperandIsConstant(
              database, root, recipe,
              read32(operands + child * kExpressionOperandSize));
        if (!constant)
          break;
        operand = read32(operands);
      }
      if (operand & kExpressionOperandLeafFlag) {
        ExpressionLeafInfo leaf{};
        if (!expressionLeaf(database, root,
                            operand & ~kExpressionOperandLeafFlag, leaf))
          return false;
        if (vpiObjectSetContains(VPIObjectSetID::NetObjects, leaf.kind) ||
            (ownerKind == uint32_t(Kind::TchkTerm) &&
             vpiObjectSetContains(VPIObjectSetID::DataVariableObjects,
                                  leaf.kind)))
          specifyTermSignals.try_emplace(unpackTableIndex(read32(root)),
                                         leaf.cursor);
      }
    }
    if (!recipe) {
      if (primitiveDelay)
        primitiveDelayArities.try_emplace(read32(root), 1);
      continue;
    }
    const uint8_t *rootNode = expressionNode(database, recipe, 0);
    Kind rootKind = static_cast<Kind>(read16(rootNode));
    uint16_t rootCode = read16(rootNode + 2);
    if (((rootKind == Kind::Constant &&
          rootCode == talos::reflection::vpiNullConstant) ||
         (rootKind == Kind::Operation &&
          rootCode == talos::reflection::vpiNullOperation)) &&
        ((ownerKind != uint32_t(Kind::SysTaskCall) &&
          ownerKind != uint32_t(Kind::SysFuncCall)) ||
         selector != uint16_t(Rel::ArgumentRel) || !iterate))
      return false;
    bool delayList =
        rootKind == Kind::Operation &&
        read16(rootNode + 2) == talos::reflection::vpiPathDelayListOperation;
    if (delayList && !pathDelay && !timingCheckDelay && !primitiveDelay)
      return false;
    if (primitiveDelay) {
      unsigned arity = delayList ? read32(rootNode + 12) : 1;
      if (arity > talos::reflection::vpiPrimitiveDelayMaxArity(ownerKind))
        return false;
      primitiveDelayArities.try_emplace(read32(root), arity);
    }
    if ((pathDelay || timingCheckDelay || primitiveDelay) &&
        !expressionOperandIsConstant(database, root, recipe, 0, true))
      return false;
    if (timingCheckDelay && talos::reflection::vpiTimingCheckLimitCount(
                                read16(database.data + owner + 30)) !=
                                (delayList ? read32(rootNode + 12) : 1))
      return false;
    if (timingCheckArgument &&
        (checkFlags & talos::reflection::timingCheckHasNotifier) &&
        expectedOrdinal ==
            talos::reflection::vpiTimingCheckNotifierOrdinal(checkFlags) &&
        !talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::DataVariableObjects,
            uint32_t(rootKind)))
      return false;
    if ((rootKind == Kind::EventControl && !clockingEvent) ||
        ((rootKind == Kind::DelayControl) != delayControl) ||
        (rootKind == Kind::Constant &&
         read16(rootNode + 2) == talos::reflection::vpiOneStepConstant &&
         !clockingSkew && !proceduralDelay))
      return false;
    if (clockingSkew) {
      uint32_t value =
          delayControl
              ? read32(database.data + database.expressionOperands +
                       (uint64_t{read32(recipe + 12)} + read32(rootNode + 8)) *
                           kExpressionOperandSize)
              : 0;
      const uint8_t *literal = (value & kExpressionOperandLeafFlag)
                                   ? nullptr
                                   : expressionNode(database, recipe, value);
      if (!literal) {
        ExpressionLeafInfo leaf;
        VPIFrozenValue frozen{};
        if (!expressionLeaf(database, root, value & ~kExpressionOperandLeafFlag,
                            leaf) ||
            !talos::reflection::isVPIConstantDeclaration(leaf.kind) ||
            !frozenExpressionLeaf(database, leaf.cursor, frozen) ||
            !validClockingDelayLiteral(frozen))
          return false;
      } else if (read16(literal) == uint16_t(Kind::Constant)) {
        VPIFrozenValue frozen{};
        if (read16(literal + 2) != talos::reflection::vpiOneStepConstant &&
            (!expressionFrozen(database, read32(literal + 28), frozen) ||
             !validClockingDelayLiteral(frozen)))
          return false;
      } else {
        if (!clockingDelayIsConstant(database, root, recipe, value))
          return false;
        if (!expressionFloatingKind(database, read32(literal + 4))) {
          auto evaluated =
              evaluateIntegerExpression(database, root, recipe, value);
          if (evaluated &&
              (talos::designbytecode::anyUnknown(evaluated->value) ||
               evaluated->negative()))
            return false;
        }
      }
    }
    bool formalProjection =
        assertionBody && read32(rootNode + 4) == UINT32_MAX &&
        read32(rootNode + 28) == talos::reflection::expressionMatchProjection &&
        talos::reflection::isVPIFormalMatchProjectionSlot(
            ownerKind, selector, iterate, uint32_t(rootKind));
    if (!formalProjection && !talos::reflection::vpiObjectSetContains(
                                 edge->targets, uint32_t(rootKind)))
      return false;
    bool hasSymbolicBounds = !symbolicBoundTemplates.empty() &&
                             symbolicBoundTemplates[read32(root + 4)];
    if (hasSymbolicBounds && !assertionBody)
      return false;
    for (uint32_t ordinal = 0; ordinal != read32(recipe + 8); ++ordinal) {
      const uint8_t *node = expressionNode(database, recipe, ordinal);
      Kind kind = static_cast<Kind>(read16(node));
      if (hasSymbolicBounds && kind == Kind::Operation &&
          read32(node + 4) == UINT32_MAX &&
          (talos::reflection::expressionSourceFlags(read32(node + 28)) &
           talos::reflection::expressionTemporal)) {
        uint32_t code = read16(node + 2);
        uint32_t first = talos::reflection::firstVPITemporalBound(code);
        std::optional<uint32_t> previous;
        auto isBoundFormal = [&](const ExpressionLeafInfo &leaf) {
          return isBoundFormalType(leaf.kind, leaf.semantic) &&
                 isStaticObjectOffset(database, leaf.cursor) &&
                 talos::reflection::decodeAssertionFormalDirection(
                     read16(database.data + leaf.cursor + 30)) == 5;
        };
        auto formalCursor = [&](uint32_t operand) -> uint64_t {
          ExpressionLeafInfo leaf;
          if (!expressionLeaf(database, root,
                              operand & ~kExpressionOperandLeafFlag, leaf) ||
              !isBoundFormal(leaf))
            return 0;
          return leaf.cursor;
        };
        auto operandAt = [&](const uint8_t *expression, uint32_t child) {
          return read32(
              database.data + database.expressionOperands +
              (uint64_t{read32(recipe + 12)} + read32(expression + 8) + child) *
                  kExpressionOperandSize);
        };
        auto equalBounds = [&](uint32_t left, uint32_t right) {
          if ((left ^ right) & kExpressionOperandLeafFlag)
            return false;
          if (left & kExpressionOperandLeafFlag)
            return formalCursor(left) == formalCursor(right);
          std::vector<std::pair<uint32_t, uint32_t>> pending{{left, right}};
          while (!pending.empty()) {
            auto [lhs, rhs] = pending.back();
            pending.pop_back();
            if ((lhs ^ rhs) & kExpressionOperandLeafFlag)
              return false;
            if (lhs & kExpressionOperandLeafFlag) {
              ExpressionLeafInfo leftLeaf, rightLeaf;
              if (!expressionLeaf(database, root,
                                  lhs & ~kExpressionOperandLeafFlag,
                                  leftLeaf) ||
                  !expressionLeaf(database, root,
                                  rhs & ~kExpressionOperandLeafFlag,
                                  rightLeaf) ||
                  leftLeaf.cursor != rightLeaf.cursor)
                return false;
              continue;
            }
            const uint8_t *leftNode = expressionNode(database, recipe, lhs);
            const uint8_t *rightNode = expressionNode(database, recipe, rhs);
            // Compare syntax and intrinsic literal type, including the
            // same frozen value, independently of source coordinates.
            if (read32(leftNode) != read32(rightNode) ||
                read32(leftNode + 4) != read32(rightNode + 4) ||
                read32(leftNode + 28) != read32(rightNode + 28) ||
                read32(leftNode + 12) != read32(rightNode + 12))
              return false;
            bool system = read16(leftNode) == uint16_t(Kind::SysFuncCall);
            if (system &&
                lexicalSystemFunction(
                    database, expressionOperandShape(database, recipe,
                                                     operandAt(leftNode, 0))) !=
                    lexicalSystemFunction(
                        database,
                        expressionOperandShape(database, recipe,
                                               operandAt(rightNode, 0))))
              return false;
            for (uint32_t i = system; i != read32(leftNode + 12); ++i)
              pending.emplace_back(operandAt(leftNode, i),
                                   operandAt(rightNode, i));
          }
          return true;
        };
        for (uint32_t child = first; child < read32(node + 12); ++child) {
          uint32_t operand = operandAt(node, child);
          if (operand & kExpressionOperandLeafFlag) {
            if (!formalCursor(operand))
              return false;
          } else if (isLexicalBound(
                         expressionNode(database, recipe, operand))) {
            bool hasLexicalUse = false;
            std::vector<uint32_t> pending{operand};
            while (!pending.empty()) {
              uint32_t current = pending.back();
              pending.pop_back();
              if (current & kExpressionOperandLeafFlag) {
                ExpressionLeafInfo leaf;
                if (!expressionLeaf(database, root,
                                    current & ~kExpressionOperandLeafFlag,
                                    leaf))
                  return false;
                if (talos::reflection::isVPIAssertionFormal(leaf.kind)) {
                  if (!isBoundFormal(leaf))
                    return false;
                  hasLexicalUse = true;
                } else {
                  VPIFrozenValue constant{};
                  if (!frozenExpressionLeaf(database, leaf.cursor, constant))
                    return false;
                }
                continue;
              }
              const uint8_t *entry = expressionNode(database, recipe, current);
              if (!isLexicalBound(entry))
                continue; // A typed literal, checked by recipe validation.
              bool call =
                  talos::reflection::isVPILexicalFunctionCall(read16(entry));
              hasLexicalUse |= call;
              bool typeQuery =
                  read16(entry) == uint16_t(Kind::SysFuncCall) &&
                  lexicalSystemFunction(
                      database, expressionOperandShape(database, recipe,
                                                       operandAt(entry, 0))) ==
                      "$bits";
              // The first operand carries the callee or built-in metadata.
              for (uint32_t i = call; i != read32(entry + 12); ++i) {
                uint32_t actual = operandAt(entry, i);
                const uint8_t *shape =
                    typeQuery ? expressionOperandShape(database, recipe, actual)
                              : nullptr;
                if (shape && talos::reflection::isVPIVariableOrNetDeclaration(
                                 read16(shape + 4)))
                  continue; // The template proved the exact typed query
                            // argument.
                pending.push_back(actual);
              }
            }
            if (!hasLexicalUse)
              return false;
          } else {
            continue; // A fixed or unbounded operand was checked with its
                      // recipe.
          }
          if (previous && code != 90 && code != 91 &&
              equalBounds(*previous, operand))
            return false;
          previous = operand;
        }
      }
      if (kind == Kind::Operation && read32(node + 4) == UINT32_MAX &&
          read32(node + 28) == talos::reflection::expressionLetTemplate &&
          !letTemplateRoot)
        return false;
      if (!isClockingReferenceNode(node) && read32(node + 4) == UINT32_MAX &&
          read32(node + 28) == talos::reflection::expressionMatchProjection) {
        if (talos::reflection::isVPIAssertionFormal(uint32_t(kind)) &&
            !assertionBody)
          return false;
        continue;
      }
      if (talos::reflection::isVPIMatchAssignment(uint32_t(kind))) {
        auto firstOperand = [&](const uint8_t *expression) {
          return read32(
              database.data + database.expressionOperands +
              (uint64_t{read32(recipe + 12)} + read32(expression + 8)) *
                  kExpressionOperandSize);
        };
        uint32_t lhs = firstOperand(node);
        while (!(lhs & kExpressionOperandLeafFlag)) {
          const uint8_t *selection = expressionNode(database, recipe, lhs);
          if (!selection ||
              !talos::reflection::isVPIMatchLvalueSelection(read16(selection)))
            return false;
          lhs = firstOperand(selection);
        }
        ExpressionLeafInfo value;
        if (!expressionLeaf(database, root, lhs & ~kExpressionOperandLeafFlag,
                            value) ||
            !isStaticObjectOffset(database, value.cursor) ||
            !(read16(database.data + value.cursor + 30) &
              TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL))
          return false;
        assertionLexicalUses.emplace_back(owner, value.cursor);
        continue;
      }
      if (uint32_t invocationDecl = uint32_t(
              talos::reflection::vpiInvocationDeclaration(uint32_t(kind)))) {
        const uint8_t *slot =
            database.data + database.expressionOperands +
            (uint64_t{read32(recipe + 12)} + read32(node + 8)) *
                kExpressionOperandSize;
        uint32_t operand = read32(slot), packedDecl = 0;
        ExpressionLeafInfo declaration;
        if (!(operand & kExpressionOperandLeafFlag) ||
            !expressionLeaf(database, root,
                            operand & ~kExpressionOperandLeafFlag,
                            declaration) ||
            declaration.kind != invocationDecl ||
            !packedObjectReferenceForCursor(database, declaration.cursor,
                                            packedDecl))
          return false;
        auto [count, inserted] =
            invocationFormalCounts.try_emplace(packedDecl, 0);
        if (inserted)
          count->second = declarationFormalCount(
              database, packedDecl,
              uint16_t(kind == Kind::FuncCall ? Kind::IODecl
                                              : Kind::SeqFormalDecl));
        if ((kind != Kind::FuncCall || count->second) &&
            read32(node + 12) - 1 != count->second)
          return false;
      }
      if (isZeroReplicationNode(node)) {
        uint64_t first = uint64_t{read32(recipe + 12)} + read32(node + 8);
        uint32_t operand = read32(database.data + database.expressionOperands +
                                  first * kExpressionOperandSize);
        int64_t multiplier = 0;
        if (!expressionKnownInteger(database, root, recipe, operand,
                                    multiplier) ||
            multiplier != 0)
          return false;
      }
      if (kind == Kind::Constant ||
          talos::reflection::isVPILexicalFunctionCall(uint32_t(kind)) ||
          read32(node + 4) == UINT32_MAX)
        continue;
      uint64_t width = 0;
      uint32_t flags = 0;
      uint16_t code = read16(node + 2);
      bool minTypMax = kind == Kind::Operation &&
                       code == talos::reflection::vpiMinTypMaxOperation;
      uint32_t floatingResult = 0;
      uint32_t semantic = read32(node + 4);
      if (!expressionIntegral(database, semantic, width, flags)) {
        if (kind != Kind::Operation ||
            !(floatingResult = expressionFloatingKind(database, semantic)))
          return false;
        width = 64;
        flags = 0;
      }
      bool realArithmetic = floatingResult && !minTypMax;
      auto operandAt = [&](uint32_t child) {
        return read32(
            database.data + database.expressionOperands +
            (uint64_t{read32(recipe + 12)} + read32(node + 8) + child) *
                kExpressionOperandSize);
      };
      auto typeAt = [&](uint32_t child, uint64_t &bits, uint32_t &typeFlags,
                        uint32_t *outSemantic = nullptr,
                        uint32_t *outFloatingKind = nullptr) {
        uint32_t operand = operandAt(child), semantic = 0;
        if (operand & kExpressionOperandLeafFlag) {
          const uint8_t *shape = database.data + database.expressionLeafShapes +
                                 (uint64_t{read32(recipe + 24)} +
                                  (operand & ~kExpressionOperandLeafFlag)) *
                                     kExpressionLeafShapeSize;
          semantic = read32(shape);
        } else
          semantic = read32(expressionNode(database, recipe, operand) + 4);
        if (outSemantic)
          *outSemantic = semantic;
        uint32_t floating = (minTypMax || realArithmetic)
                                ? expressionFloatingKind(database, semantic)
                                : 0;
        if (outFloatingKind)
          *outFloatingKind = floating;
        if (floating) {
          bits = 64;
          typeFlags = 0;
          return true;
        }
        return expressionIntegral(database, semantic, bits, typeFlags);
      };
      bool member =
          talos::reflection::isVPIExpressionMember(uint32_t(kind), code);
      if (kind == Kind::VarSelect || member) {
        const uint8_t *parent =
            expressionOperandShape(database, recipe, operandAt(0));
        if (!parent || read32(parent) >= database.semanticTypeCount)
          return false;
        uint32_t parentKind = read16(parent + 4);
        const uint8_t *type = database.data + database.semanticTypes +
                              uint64_t{read32(parent)} * kSemanticTypeSize;
        uint32_t typeKind = read32(type) & 0xff;
        if (member ? (parentKind != uint32_t(Kind::StructVar) &&
                      parentKind != uint32_t(Kind::UnionVar))
                   : (parentKind != uint32_t(Kind::RegArray) ||
                      (typeKind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
                       typeKind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
                       typeKind != TALOS_RT_DESIGN_SEMANTIC_QUEUE)))
          return false;
        uint32_t ordinal = member ? code - 1 : 0;
        // Each index of a variable select takes one dimension of the array;
        // only the elements of a fixed array can be selected from again.
        uint32_t element = read32(parent);
        const uint32_t levels = member ? 1 : read32(node + 12) - 1;
        for (uint32_t level = 0; level != levels; ++level) {
          type = database.data + database.semanticTypes +
                 uint64_t{element} * kSemanticTypeSize;
          if (ordinal >= read32(type + 8) ||
              (levels > 1 && (read32(type) & 0xff) !=
                                 TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY))
            return false;
          element = read32(database.data + database.semanticTypeEdges +
                           uint64_t{read32(type + 4) + ordinal} *
                               kSemanticTypeEdgeSize);
          if (element >= database.semanticTypeCount)
            return false;
          uint64_t indexWidth = 0;
          uint32_t indexFlags = 0;
          if (!member && !typeAt(level + 1, indexWidth, indexFlags))
            return false;
        }
        if (element != semantic)
          return false;
        continue;
      }
      bool fourState = false;
      if (kind == Kind::Operation) {
        if (code != 33 && code != 34) {
          std::array<talos::reflection::VPIIntegralExpressionShape, 3> shapes{};
          uint32_t count = read32(node + 12);
          uint32_t realtimeOperands = 0;
          uint32_t selected =
              minTypMax
                  ? talos::reflection::vpiMinTypMaxOperand(read32(node + 28))
                  : UINT32_MAX;
          if (count > shapes.size())
            return false;
          for (uint32_t child = 0; child != count; ++child) {
            uint64_t bits = 0;
            uint32_t typeFlags = 0;
            uint32_t floatingKind = 0;
            if (!typeAt(child, bits, typeFlags, nullptr, &floatingKind) ||
                (child == selected && floatingKind != floatingResult))
              return false;
            if (floatingKind)
              realtimeOperands |= 1u << child;
            uint32_t operand = operandAt(child), childCode = 0;
            if (!(operand & kExpressionOperandLeafFlag)) {
              const uint8_t *childNode =
                  expressionNode(database, recipe, operand);
              if (read16(childNode) == uint32_t(Kind::Operation))
                childCode = read16(childNode + 2);
            }
            shapes[child] = {
                bits, bool(typeFlags & TALOS_RT_DESIGN_SEMANTIC_SIGNED),
                bool(typeFlags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE),
                childCode};
          }
          talos::reflection::VPIIntegralExpressionShape resultShape{
              width, bool(flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED),
              bool(flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE)};
          if (!(realArithmetic
                    ? talos::reflection::validVPIRealArithmetic(
                          code, shapes.data(), count, realtimeOperands != 0)
                : minTypMax
                    ? talos::reflection::validVPIMinTypMaxOperator(
                          resultShape, shapes.data(), count, read32(node + 28),
                          floatingResult != 0, realtimeOperands)
                    : talos::reflection::validVPIIntegralOperator(
                          code, resultShape, shapes.data(), count)))
            return false;
          continue;
        }
        bool repeated = read16(node + 2) == 34;
        int64_t multiplier = 1;
        if (repeated && (!expressionKnownInteger(database, root, recipe,
                                                 operandAt(0), multiplier) ||
                         multiplier <= 0))
          return false;
        uint64_t sum = 0;
        for (uint32_t child = repeated ? 1 : 0; child != read32(node + 12);
             ++child) {
          uint32_t operand = operandAt(child);
          if (!(operand & kExpressionOperandLeafFlag) &&
              isZeroReplicationNode(expressionNode(database, recipe, operand)))
            continue;
          uint64_t bits = 0;
          uint32_t typeFlags = 0;
          if (!typeAt(child, bits, typeFlags) || bits > UINT64_MAX - sum)
            return false;
          sum += bits;
          fourState |= (typeFlags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0;
        }
        if (sum > UINT64_MAX / uint64_t(multiplier) ||
            sum * uint64_t(multiplier) != width)
          return false;
      } else {
        uint64_t bits = 0;
        uint32_t typeFlags = 0, semantic = 0;
        if (!typeAt(0, bits, typeFlags, &semantic))
          return false;
        if ((typeFlags & UINT32_C(0xff)) ==
            TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY) {
          const uint8_t *parent = database.data + database.semanticTypes +
                                  uint64_t{semantic} * kSemanticTypeSize;
          const uint8_t *edge =
              database.data + database.semanticTypeEdges +
              uint64_t{read32(parent + 4)} * kSemanticTypeEdgeSize;
          uint64_t stride = 0;
          if (semanticPackedBitWidth(database, read32(edge), &stride) !=
                  TALOS_RT_OK ||
              stride != 1)
            return false;
        }
        fourState = (typeFlags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0;
        if (talos::reflection::isVPIBitSelection(uint32_t(kind))) {
          uint32_t parent = operandAt(0), parentKind = 0;
          if (parent & kExpressionOperandLeafFlag) {
            const uint8_t *shape = database.data +
                                   database.expressionLeafShapes +
                                   (uint64_t{read32(recipe + 24)} +
                                    (parent & ~kExpressionOperandLeafFlag)) *
                                       kExpressionLeafShapeSize;
            parentKind = read16(shape + 4);
          } else
            parentKind = read16(expressionNode(database, recipe, parent));
          if (width != 1 ||
              talos::reflection::vpiScalarBitSelectionKind(parentKind) !=
                  uint32_t(kind) ||
              fourState != bool(flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE))
            return false;
          continue;
        }
        int64_t last = 0;
        if (!expressionKnownInteger(database, root, recipe, operandAt(2), last))
          return false;
        if (kind == Kind::IndexedPartSelect) {
          if (last <= 0 || uint64_t(last) != width)
            return false;
        } else {
          int64_t firstBound = 0;
          if (!expressionKnownInteger(database, root, recipe, operandAt(1),
                                      firstBound))
            return false;
          uint64_t distance = firstBound >= last
                                  ? uint64_t(firstBound) - uint64_t(last)
                                  : uint64_t(last) - uint64_t(firstBound);
          if (distance == UINT64_MAX || distance + 1 != width)
            return false;
          const uint8_t *type = database.data + database.semanticTypes +
                                uint64_t{semantic} * kSemanticTypeSize;
          int64_t left = static_cast<int64_t>(read64(type + 32)),
                  right = static_cast<int64_t>(read64(type + 40));
          // Canonical scalar integral types have an implicit descending
          // [width-1:0] range when the source semantic has no explicit range.
          bool descending = left >= right;
          if (firstBound != last && (left != right || bits > 1) &&
              (firstBound > last) != descending)
            return false;
        }
      }
      if (fourState != bool(flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE))
        return false;
    }
  }
  if (std::find(templatesUsed.begin(), templatesUsed.end(), 0) !=
          templatesUsed.end() ||
      std::find(leavesUsed.begin(), leavesUsed.end(), 0) != leavesUsed.end() ||
      std::find(boundUsed.begin(), boundUsed.end(), 0) != boundUsed.end())
    return false;
  std::unordered_set<uint64_t> pairs;
  for (uint32_t index = 0; index != database.expressionBoundMemberCount;
       ++index) {
    const uint8_t *pair = database.data + database.expressionBoundMembers +
                          uint64_t{index} * kExpressionBoundMemberSize;
    if (!pairs.insert(uint64_t{read32(pair)} << 32 | read32(pair + 4)).second)
      return false;
  }
  return true;
}
