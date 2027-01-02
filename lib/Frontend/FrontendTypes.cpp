//===- FrontendTypes.cpp - Slang dialect types and enumerations -----------===//
//
// SlangTypeConverter's members, the conversions of slang enumerations to the
// Slang dialect's, and the type predicates several importer files share.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

using namespace mlir;

namespace talos::frontend {

namespace {

/// A class handle constant can only be null. Containers can themselves
/// hold aggregates with managed members.
bool supportsMemberDefault(const slang::ast::Type &type) {
  const slang::ast::Type &canonical = type.getCanonicalType();
  if (canonical.isIntegral() || canonical.isFloating() || canonical.isEvent() ||
      canonical.isString() || canonical.isClass())
    return true;
  if (canonical.isUnpackedArray())
    return supportsMemberDefault(*canonical.getArrayElementType());
  if (canonical.kind == slang::ast::SymbolKind::UnpackedStructType)
    return llvm::all_of(canonical.as<slang::ast::UnpackedStructType>().fields,
                        [](const slang::ast::FieldSymbol *field) {
                          return supportsMemberDefault(field->getType());
                        });
  return false;
}

/// The spelling of a struct member's default: formatDataConstant's, a
/// string's characters as written, and `[e0,e1]` for an unpacked aggregate.
/// A string in an aggregate is quoted, with `\` before each of its `"` and
/// `\` characters, so that none of its characters reads as a separator.
std::string formatMemberDefault(const slang::ConstantValue &value,
                                bool twoState, bool nested = false) {
  if (value.isString() && nested) {
    std::string text = "\"";
    for (char character : value.str()) {
      if (character == '"' || character == '\\')
        text += '\\';
      text += character;
    }
    return text + '"';
  }
  if (!value.isContainer())
    return formatDataConstant(value, twoState);
  std::string text = "[";
  auto append = [&](const slang::ConstantValue &item) {
    if (text.size() > 1)
      text += ',';
    text += formatMemberDefault(item, twoState, /*nested=*/true);
  };
  if (value.isMap()) {
    // Key/value pairs followed by the optional default (odd length).
    for (const auto &[key, item] : *value.map()) {
      append(key);
      append(item);
    }
    if (value.map()->defaultValue)
      append(value.map()->defaultValue);
  } else if (value.isQueue()) {
    for (const auto &item : *value.queue())
      append(item);
  } else {
    for (const auto &item : value.elements())
      append(item);
  }
  return text + ']';
}

} // namespace

const slang::ast::Type &unwrapTypeAliases(const slang::ast::Type &type) {
  const slang::ast::Type *current = &type;
  while (current->kind == slang::ast::SymbolKind::TypeAlias)
    current = &current->as<slang::ast::TypeAliasType>().targetType.getType();
  return *current;
}

// Slang's canonical PackedArrayType inherits signedness from its element type.
// That loses the distinction between an explicitly signed packed declaration
// and an unsigned packed dimension wrapped around a signed typedef. Preserve
// that distinction by following the non-canonical type graph, where typedef
// boundaries remain visible.
bool isWholeTypeSigned(const slang::ast::Type &sourceType) {
  const slang::ast::Type &type = unwrapTypeAliases(sourceType);
  if (type.kind != slang::ast::SymbolKind::PackedArrayType)
    return type.isSigned();

  const slang::ast::Type *element =
      &type.as<slang::ast::PackedArrayType>().elementType;
  while (element->kind == slang::ast::SymbolKind::PackedArrayType)
    element = &element->as<slang::ast::PackedArrayType>().elementType;
  if (element->kind == slang::ast::SymbolKind::TypeAlias)
    return false;
  return element->isSigned();
}

ir::SVArgumentDirection convertEnum(slang::ast::ArgumentDirection direction) {
  switch (direction) {
  case slang::ast::ArgumentDirection::In:
    return ir::SVArgumentDirection::In;
  case slang::ast::ArgumentDirection::Out:
    return ir::SVArgumentDirection::Out;
  case slang::ast::ArgumentDirection::InOut:
    return ir::SVArgumentDirection::InOut;
  case slang::ast::ArgumentDirection::Ref:
    return ir::SVArgumentDirection::Ref;
  }
  llvm_unreachable("unknown slang argument direction");
}

ir::SVDriveStrength convertEnum(slang::ast::DriveStrength strength) {
  switch (strength) {
  case slang::ast::DriveStrength::Supply:
    return ir::SVDriveStrength::Supply;
  case slang::ast::DriveStrength::Strong:
    return ir::SVDriveStrength::Strong;
  case slang::ast::DriveStrength::Pull:
    return ir::SVDriveStrength::Pull;
  case slang::ast::DriveStrength::Weak:
    return ir::SVDriveStrength::Weak;
  case slang::ast::DriveStrength::HighZ:
    return ir::SVDriveStrength::HighZ;
  }
  llvm_unreachable("unknown slang drive strength");
}

ir::SVChargeStrength convertEnum(slang::ast::ChargeStrength strength) {
  switch (strength) {
  case slang::ast::ChargeStrength::Small:
    return ir::SVChargeStrength::Small;
  case slang::ast::ChargeStrength::Medium:
    return ir::SVChargeStrength::Medium;
  case slang::ast::ChargeStrength::Large:
    return ir::SVChargeStrength::Large;
  }
  llvm_unreachable("unknown slang charge strength");
}

ir::SVDefinitionKind convertEnum(slang::ast::DefinitionKind kind) {
  switch (kind) {
  case slang::ast::DefinitionKind::Module:
    return ir::SVDefinitionKind::Module;
  case slang::ast::DefinitionKind::Interface:
    return ir::SVDefinitionKind::Interface;
  case slang::ast::DefinitionKind::Program:
    return ir::SVDefinitionKind::Program;
  }
  llvm_unreachable("unknown slang definition kind");
}

ir::SVProceduralBlockKind convertEnum(slang::ast::ProceduralBlockKind kind) {
  switch (kind) {
  case slang::ast::ProceduralBlockKind::Initial:
    return ir::SVProceduralBlockKind::Initial;
  case slang::ast::ProceduralBlockKind::Final:
    return ir::SVProceduralBlockKind::Final;
  case slang::ast::ProceduralBlockKind::Always:
    return ir::SVProceduralBlockKind::Always;
  case slang::ast::ProceduralBlockKind::AlwaysComb:
    return ir::SVProceduralBlockKind::AlwaysComb;
  case slang::ast::ProceduralBlockKind::AlwaysLatch:
    return ir::SVProceduralBlockKind::AlwaysLatch;
  case slang::ast::ProceduralBlockKind::AlwaysFF:
    return ir::SVProceduralBlockKind::AlwaysFF;
  }
  llvm_unreachable("unknown slang procedural block kind");
}

ir::SVStatementBlockKind convertEnum(slang::ast::StatementBlockKind kind) {
  switch (kind) {
  case slang::ast::StatementBlockKind::Sequential:
    return ir::SVStatementBlockKind::Sequential;
  case slang::ast::StatementBlockKind::JoinAll:
    return ir::SVStatementBlockKind::JoinAll;
  case slang::ast::StatementBlockKind::JoinAny:
    return ir::SVStatementBlockKind::JoinAny;
  case slang::ast::StatementBlockKind::JoinNone:
    return ir::SVStatementBlockKind::JoinNone;
  }
  llvm_unreachable("unknown slang statement block kind");
}

ir::SVSubroutineKind convertEnum(slang::ast::SubroutineKind kind) {
  switch (kind) {
  case slang::ast::SubroutineKind::Function:
    return ir::SVSubroutineKind::Function;
  case slang::ast::SubroutineKind::Task:
    return ir::SVSubroutineKind::Task;
  }
  llvm_unreachable("unknown slang subroutine kind");
}

ir::SVUnaryOperator convertEnum(slang::ast::UnaryOperator op) {
  static_assert(static_cast<int>(slang::ast::UnaryOperator::Plus) == 0 &&
                static_cast<int>(slang::ast::UnaryOperator::Postdecrement) ==
                    13);
#define MAP_UNARY(Name)                                                        \
  case slang::ast::UnaryOperator::Name:                                        \
    return ir::SVUnaryOperator::Name
  switch (op) {
    MAP_UNARY(Plus);
    MAP_UNARY(Minus);
    MAP_UNARY(BitwiseNot);
    MAP_UNARY(BitwiseAnd);
    MAP_UNARY(BitwiseOr);
    MAP_UNARY(BitwiseXor);
    MAP_UNARY(BitwiseNand);
    MAP_UNARY(BitwiseNor);
    MAP_UNARY(BitwiseXnor);
    MAP_UNARY(LogicalNot);
    MAP_UNARY(Preincrement);
    MAP_UNARY(Predecrement);
    MAP_UNARY(Postincrement);
    MAP_UNARY(Postdecrement);
  }
#undef MAP_UNARY
  llvm_unreachable("unknown slang unary operator");
}

ir::SVBinaryOperator convertEnum(slang::ast::BinaryOperator op) {
  static_assert(static_cast<int>(slang::ast::BinaryOperator::Add) == 0 &&
                static_cast<int>(slang::ast::BinaryOperator::Power) == 27);
#define MAP_BINARY(Name)                                                       \
  case slang::ast::BinaryOperator::Name:                                       \
    return ir::SVBinaryOperator::Name
  switch (op) {
    MAP_BINARY(Add);
    MAP_BINARY(Subtract);
    MAP_BINARY(Multiply);
    MAP_BINARY(Divide);
    MAP_BINARY(Mod);
    MAP_BINARY(BinaryAnd);
    MAP_BINARY(BinaryOr);
    MAP_BINARY(BinaryXor);
    MAP_BINARY(BinaryXnor);
    MAP_BINARY(Equality);
    MAP_BINARY(Inequality);
    MAP_BINARY(CaseEquality);
    MAP_BINARY(CaseInequality);
    MAP_BINARY(GreaterThanEqual);
    MAP_BINARY(GreaterThan);
    MAP_BINARY(LessThanEqual);
    MAP_BINARY(LessThan);
    MAP_BINARY(WildcardEquality);
    MAP_BINARY(WildcardInequality);
    MAP_BINARY(LogicalAnd);
    MAP_BINARY(LogicalOr);
    MAP_BINARY(LogicalImplication);
    MAP_BINARY(LogicalEquivalence);
    MAP_BINARY(LogicalShiftLeft);
    MAP_BINARY(LogicalShiftRight);
    MAP_BINARY(ArithmeticShiftLeft);
    MAP_BINARY(ArithmeticShiftRight);
    MAP_BINARY(Power);
  }
#undef MAP_BINARY
  llvm_unreachable("unknown slang binary operator");
}

ir::SVUniquePriorityCheck convertEnum(slang::ast::UniquePriorityCheck check) {
  static_assert(static_cast<int>(slang::ast::UniquePriorityCheck::None) == 0 &&
                static_cast<int>(slang::ast::UniquePriorityCheck::Priority) ==
                    3);
  return static_cast<ir::SVUniquePriorityCheck>(static_cast<int>(check));
}

ir::SVCaseCondition convertEnum(slang::ast::CaseStatementCondition condition) {
  static_assert(
      static_cast<int>(slang::ast::CaseStatementCondition::Normal) == 0 &&
      static_cast<int>(slang::ast::CaseStatementCondition::Inside) == 3);
  return static_cast<ir::SVCaseCondition>(static_cast<int>(condition));
}

ir::SVAssertionKind convertEnum(slang::ast::AssertionKind kind) {
  static_assert(static_cast<int>(slang::ast::AssertionKind::Assert) == 0 &&
                static_cast<int>(slang::ast::AssertionKind::Expect) == 5);
  return static_cast<ir::SVAssertionKind>(static_cast<int>(kind));
}

ir::SVCoverageBinKind convertEnum(slang::ast::CoverageBinSymbol::BinKind kind) {
  static_assert(static_cast<int>(slang::ast::CoverageBinSymbol::Bins) == 0 &&
                static_cast<int>(slang::ast::CoverageBinSymbol::IgnoreBins) ==
                    2);
  return static_cast<ir::SVCoverageBinKind>(static_cast<int>(kind));
}

ir::EdgeKind convertEnum(slang::ast::EdgeKind edge) {
  switch (edge) {
  case slang::ast::EdgeKind::None:
    return ir::EdgeKind::Change;
  case slang::ast::EdgeKind::PosEdge:
    return ir::EdgeKind::Posedge;
  case slang::ast::EdgeKind::NegEdge:
    return ir::EdgeKind::Negedge;
  case slang::ast::EdgeKind::BothEdges:
    return ir::EdgeKind::Both;
  }
  llvm_unreachable("unknown slang edge kind");
}

ir::SVRangeSelectionKind convertEnum(slang::ast::RangeSelectionKind kind) {
  static_assert(static_cast<int>(slang::ast::RangeSelectionKind::Simple) == 0 &&
                static_cast<int>(slang::ast::RangeSelectionKind::IndexedDown) ==
                    2);
  return static_cast<ir::SVRangeSelectionKind>(static_cast<int>(kind));
}

ir::SVVariableLifetime convertEnum(slang::ast::VariableLifetime lifetime) {
  static_assert(static_cast<int>(slang::ast::VariableLifetime::Automatic) ==
                    0 &&
                static_cast<int>(slang::ast::VariableLifetime::Static) == 1);
  return static_cast<ir::SVVariableLifetime>(static_cast<int>(lifetime));
}

ir::SVVisibility convertEnum(slang::ast::Visibility visibility) {
  static_assert(static_cast<int>(slang::ast::Visibility::Public) == 0 &&
                static_cast<int>(slang::ast::Visibility::Local) == 2);
  return static_cast<ir::SVVisibility>(static_cast<int>(visibility));
}

ir::SVRandMode convertEnum(slang::ast::RandMode mode) {
  static_assert(static_cast<int>(slang::ast::RandMode::None) == 0 &&
                static_cast<int>(slang::ast::RandMode::RandC) == 2);
  return static_cast<ir::SVRandMode>(static_cast<int>(mode));
}

ir::SVIntegralFlavor convertEnum(slang::ast::ScalarType::Kind kind) {
  switch (kind) {
  case slang::ast::ScalarType::Bit:
    return ir::SVIntegralFlavor::Bit;
  case slang::ast::ScalarType::Logic:
    return ir::SVIntegralFlavor::Logic;
  case slang::ast::ScalarType::Reg:
    return ir::SVIntegralFlavor::Reg;
  }
  llvm_unreachable("unknown slang scalar type");
}

ir::SVIntegralFlavor convertEnum(slang::ast::PredefinedIntegerType::Kind kind) {
  switch (kind) {
  case slang::ast::PredefinedIntegerType::ShortInt:
    return ir::SVIntegralFlavor::ShortInt;
  case slang::ast::PredefinedIntegerType::Int:
    return ir::SVIntegralFlavor::Int;
  case slang::ast::PredefinedIntegerType::LongInt:
    return ir::SVIntegralFlavor::LongInt;
  case slang::ast::PredefinedIntegerType::Byte:
    return ir::SVIntegralFlavor::Byte;
  case slang::ast::PredefinedIntegerType::Integer:
    return ir::SVIntegralFlavor::Integer;
  case slang::ast::PredefinedIntegerType::Time:
    return ir::SVIntegralFlavor::Time;
  }
  llvm_unreachable("unknown slang predefined integer type");
}

ir::SVNetKind convertEnum(slang::ast::NetType::NetKind kind) {
  static_assert(static_cast<int>(slang::ast::NetType::Unknown) == 0 &&
                static_cast<int>(slang::ast::NetType::UserDefined) == 14);
  return static_cast<ir::SVNetKind>(static_cast<int>(kind));
}

ir::SVCoverageTransitionRepeatKind
convertEnum(slang::ast::CoverageBinSymbol::TransRangeList::RepeatKind kind) {
  using Source = slang::ast::CoverageBinSymbol::TransRangeList;
  static_assert(static_cast<int>(Source::None) == 0 &&
                static_cast<int>(Source::Consecutive) == 1 &&
                static_cast<int>(Source::Nonconsecutive) == 2 &&
                static_cast<int>(Source::GoTo) == 3);
  return static_cast<ir::SVCoverageTransitionRepeatKind>(
      static_cast<int>(kind));
}

ir::SVNetExpansionHint convertEnum(slang::ast::NetSymbol::ExpansionHint hint) {
  static_assert(static_cast<int>(slang::ast::NetSymbol::None) == 0 &&
                static_cast<int>(slang::ast::NetSymbol::Vectored) == 1 &&
                static_cast<int>(slang::ast::NetSymbol::Scalared) == 2);
  return static_cast<ir::SVNetExpansionHint>(static_cast<int>(hint));
}

ir::SVAssertionUnaryOperator
convertEnum(slang::ast::UnaryAssertionOperator op) {
  static_assert(
      static_cast<int>(slang::ast::UnaryAssertionOperator::Not) == 0 &&
      static_cast<int>(slang::ast::UnaryAssertionOperator::SEventually) == 6);
  return static_cast<ir::SVAssertionUnaryOperator>(static_cast<int>(op));
}

ir::SVAssertionBinaryOperator
convertEnum(slang::ast::BinaryAssertionOperator op) {
  static_assert(
      static_cast<int>(slang::ast::BinaryAssertionOperator::And) == 0 &&
      static_cast<int>(
          slang::ast::BinaryAssertionOperator::NonOverlappedFollowedBy) == 14);
  return static_cast<ir::SVAssertionBinaryOperator>(static_cast<int>(op));
}

ir::SVSequenceRepetitionKind
convertEnum(slang::ast::SequenceRepetition::Kind kind) {
  static_assert(static_cast<int>(slang::ast::SequenceRepetition::Consecutive) ==
                    0 &&
                static_cast<int>(slang::ast::SequenceRepetition::GoTo) == 2);
  return static_cast<ir::SVSequenceRepetitionKind>(static_cast<int>(kind));
}

SlangTypeConverter::SlangTypeConverter(
    MLIRContext *context, SymbolReferenceBuilder buildSymbolReference,
    bool twoState)
    : context(context), twoState(twoState),
      buildSymbolReference(std::move(buildSymbolReference)) {}

Type SlangTypeConverter::convert(const slang::ast::Type &sourceType) {
  const slang::ast::Type &type = sourceType.getCanonicalType();
  if (auto found = cache.find(&type); found != cache.end())
    return found->second;

  // Aggregate and class declarations are represented by symbolic identity,
  // so recursive source type graphs do not recurse through their fields.
  Type result;
  using SK = slang::ast::SymbolKind;
  switch (type.kind) {
  case SK::PredefinedIntegerType: {
    const auto &integer = type.as<slang::ast::PredefinedIntegerType>();
    // TimeType denotes the standard unsigned four-state time atom.
    if (integer.integerKind == slang::ast::PredefinedIntegerType::Time &&
        !twoState && !type.isSigned()) {
      result = ir::TimeType::get(context);
      break;
    }
    auto range = type.getFixedRange();
    result =
        ir::IntegralType::get(context, type.getBitWidth(), type.isSigned(),
                              !twoState && type.isFourState(), range.left,
                              range.right, convertEnum(integer.integerKind));
    break;
  }
  case SK::ScalarType: {
    auto range = type.getFixedRange();
    result = ir::IntegralType::get(
        context, type.getBitWidth(), type.isSigned(),
        !twoState && type.isFourState(), range.left, range.right,
        convertEnum(type.as<slang::ast::ScalarType>().scalarKind));
    break;
  }
  case SK::FloatingType: {
    const auto &floating = type.as<slang::ast::FloatingType>();
    switch (floating.floatKind) {
    case slang::ast::FloatingType::Real:
      result = ir::RealType::get(context);
      break;
    case slang::ast::FloatingType::ShortReal:
      result = ir::ShortRealType::get(context);
      break;
    case slang::ast::FloatingType::RealTime:
      result = ir::RealtimeType::get(context);
      break;
    }
    break;
  }
  case SK::EnumType: {
    const auto &enumeration = type.as<slang::ast::EnumType>();
    std::string name = type.getHierarchicalPath();
    if (name.empty())
      name = ("$anon.enum." + std::to_string(enumeration.systemId));
    result = ir::EnumType::get(context, StringAttr::get(context, name),
                               convert(enumeration.baseType));
    SmallVector<Attribute> values;
    SmallVector<Attribute> names;
    for (const slang::ast::EnumValueSymbol &value :
         enumeration.membersOfType<slang::ast::EnumValueSymbol>()) {
      values.push_back(StringAttr::get(
          context, formatDataConstant(value.getValue(), twoState)));
      names.push_back(StringAttr::get(context, value.name));
    }
    enumDomains.push_back(DictionaryAttr::get(
        context, {NamedAttribute(StringAttr::get(context, "type"),
                                 TypeAttr::get(result)),
                  NamedAttribute(StringAttr::get(context, "values"),
                                 ArrayAttr::get(context, values)),
                  NamedAttribute(StringAttr::get(context, "names"),
                                 ArrayAttr::get(context, names))}));
    break;
  }
  case SK::PackedArrayType: {
    const auto &array = type.as<slang::ast::PackedArrayType>();
    result =
        ir::RangedPackedArrayType::get(context, convert(array.elementType),
                                       array.range.left, array.range.right);
    break;
  }
  case SK::FixedSizeUnpackedArrayType: {
    const auto &array = type.as<slang::ast::FixedSizeUnpackedArrayType>();
    result =
        ir::RangedUnpackedArrayType::get(context, convert(array.elementType),
                                         array.range.left, array.range.right);
    break;
  }
  case SK::DynamicArrayType: {
    const auto &array = type.as<slang::ast::DynamicArrayType>();
    result = ir::DynArrayType::get(context, convert(array.elementType));
    break;
  }
  case SK::DPIOpenArrayType: {
    const auto &array = type.as<slang::ast::DPIOpenArrayType>();
    result = ir::OpenArrayType::get(context, convert(array.elementType),
                                    array.isPacked);
    break;
  }
  case SK::AssociativeArrayType: {
    const auto &array = type.as<slang::ast::AssociativeArrayType>();
    Type indexType = array.indexType ? convert(*array.indexType)
                                     : Type(ir::UntypedType::get(context));
    result =
        ir::AssocArrayType::get(context, indexType, convert(array.elementType),
                                array.hasWildcardIndexType());
    break;
  }
  case SK::QueueType: {
    const auto &queue = type.as<slang::ast::QueueType>();
    result =
        ir::QueueType::get(context, convert(queue.elementType), queue.maxBound);
    break;
  }
  case SK::PackedStructType:
  case SK::UnpackedStructType:
  case SK::PackedUnionType:
  case SK::UnpackedUnionType: {
    bool isPacked =
        type.kind == SK::PackedStructType || type.kind == SK::PackedUnionType;
    bool isUnion =
        type.kind == SK::PackedUnionType || type.kind == SK::UnpackedUnionType;
    bool isTagged = false;
    bool isSigned = false;
    bool isFourState = false;
    bool isSoft = false;
    uint64_t bitWidth = 0;
    uint64_t selectableWidth = 0;
    uint64_t bitstreamWidth = 0;
    uint32_t tagBits = 0;
    if (type.kind == SK::PackedUnionType) {
      const auto &value = type.as<slang::ast::PackedUnionType>();
      isTagged = value.isTagged;
      isSoft = value.isSoft;
      tagBits = value.tagBits;
    } else if (type.kind == SK::UnpackedUnionType) {
      const auto &value = type.as<slang::ast::UnpackedUnionType>();
      isTagged = value.isTagged;
      selectableWidth = value.selectableWidth;
      bitstreamWidth = value.bitstreamWidth;
    } else if (type.kind == SK::UnpackedStructType) {
      const auto &value = type.as<slang::ast::UnpackedStructType>();
      selectableWidth = value.selectableWidth;
      bitstreamWidth = value.bitstreamWidth;
    }
    if (isPacked) {
      bitWidth = type.getBitWidth();
      isSigned = type.isSigned();
      isFourState = !twoState && type.isFourState();
      selectableWidth = bitWidth;
      bitstreamWidth = bitWidth;
    }
    std::string name = type.getHierarchicalPath();
    if (name.empty())
      name = type.toString();

    const slang::ast::Scope *aggregateScope = nullptr;
    if (type.kind == SK::PackedStructType)
      aggregateScope = &type.as<slang::ast::PackedStructType>();
    else if (type.kind == SK::UnpackedStructType)
      aggregateScope = &type.as<slang::ast::UnpackedStructType>();
    else if (type.kind == SK::PackedUnionType)
      aggregateScope = &type.as<slang::ast::PackedUnionType>();
    else
      aggregateScope = &type.as<slang::ast::UnpackedUnionType>();
    SmallVector<Attribute> fields;
    for (const slang::ast::FieldSymbol &field :
         aggregateScope->membersOfType<slang::ast::FieldSymbol>()) {
      SmallVector<NamedAttribute, 6> entries{
          NamedAttribute(StringAttr::get(context, "name"),
                         StringAttr::get(context, field.name)),
          NamedAttribute(StringAttr::get(context, "type"),
                         TypeAttr::get(convert(field.getType()))),
          NamedAttribute(StringAttr::get(context, "ordinal"),
                         IntegerAttr::get(IntegerType::get(context, 32),
                                          field.fieldIndex)),
          NamedAttribute(StringAttr::get(context, "packed_offset"),
                         IntegerAttr::get(IntegerType::get(context, 64),
                                          isPacked ? field.bitOffset : 0)),
          NamedAttribute(
              StringAttr::get(context, "rand_mode"),
              IntegerAttr::get(IntegerType::get(context, 32),
                               static_cast<uint32_t>(field.randMode))),
      };
      // IEEE 1800-2023 7.2.2: a member's constant initializer is part of
      // the unpacked struct type's default value, wherever that default
      // arises.
      if (type.kind == SK::UnpackedStructType)
        if (const slang::ast::Expression *initializer = field.getInitializer();
            initializer && supportsMemberDefault(field.getType())) {
          slang::ast::EvalContext evalContext(field);
          if (slang::ConstantValue value = initializer->eval(evalContext))
            entries.push_back(NamedAttribute(
                StringAttr::get(context, "initializer"),
                StringAttr::get(context,
                                formatMemberDefault(value, twoState))));
        }
      fields.push_back(DictionaryAttr::get(context, entries));
    }
    result = ir::SourceAggregateType::get(
        context, StringAttr::get(context, name), isPacked, isUnion, isTagged,
        isSigned, isFourState, isSoft, bitWidth, selectableWidth,
        bitstreamWidth, tagBits, ArrayAttr::get(context, fields));
    break;
  }
  case SK::ClassType: {
    result = ir::ClassHandleType::get(
        context, buildSymbolReference(type.as<slang::ast::ClassType>()));
    break;
  }
  case SK::CovergroupType: {
    result = ir::CovergroupHandleType::get(
        context, buildSymbolReference(type.as<slang::ast::CovergroupType>()));
    break;
  }
  case SK::VoidType:
    result = ir::VoidType::get(context);
    break;
  case SK::NullType:
    result = ir::NullType::get(context);
    break;
  case SK::CHandleType:
    result = ir::ChandleType::get(context);
    break;
  case SK::StringType:
    result = ir::StringType::get(context);
    break;
  case SK::EventType:
    result = ir::EventType::get(context);
    break;
  case SK::UnboundedType:
    result = ir::UnboundedType::get(context);
    break;
  case SK::TypeRefType:
    result = ir::TypeReferenceType::get(context);
    break;
  case SK::UntypedType:
    result = ir::UntypedType::get(context);
    break;
  case SK::SequenceType:
    result = ir::SequenceType::get(context);
    break;
  case SK::PropertyType:
    result = ir::PropertyType::get(context);
    break;
  case SK::VirtualInterfaceType: {
    const auto &interface = type.as<slang::ast::VirtualInterfaceType>();
    std::string_view modport =
        interface.modport ? interface.modport->name : std::string_view();
    SymbolRefAttr interfaceIdentity =
        getVirtualInterfaceIdentity(interface.iface.body, interface.iface);
    result = ir::VirtualInterfaceType::get(context, interfaceIdentity,
                                           StringAttr::get(context, modport));
    break;
  }
  case SK::ErrorType:
    // Slang uses ErrorType in declarations that it type-checks but does not
    // elaborate, such as parameter-dependent members of an uninstantiated
    // definition. Preserve that unavailable type without treating it as an
    // error in the selected design. Invalid* nodes reached in elaborated
    // code are diagnosed separately by recordInvalidNode.
    result = ir::ErrorType::get(context, /*invalid=*/false);
    break;
  default:
    llvm_unreachable("unhandled canonical slang semantic type");
  }

  cache.try_emplace(&type, result);
  return result;
}

SymbolRefAttr SlangTypeConverter::getVirtualInterfaceIdentity(
    const slang::ast::InstanceBodySymbol &body,
    const slang::ast::InstanceSymbol &instance) {
  for (const auto &[candidate, identity] : virtualInterfaceIdentities)
    if (candidate->hasSameType(body))
      return identity;
  SymbolRefAttr identity = buildSymbolReference(instance);
  virtualInterfaceIdentities.emplace_back(&body, identity);
  return identity;
}

ArrayAttr SlangTypeConverter::getEnumDomains() const {
  return ArrayAttr::get(context, enumDomains);
}

} // namespace talos::frontend
