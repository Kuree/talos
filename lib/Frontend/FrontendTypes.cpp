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

/// Whether a constant of `type` is plain data that a struct type's default can
/// hold: integral, real, a string, an event (whose only constant is null), or
/// a fixed unpacked array or unpacked struct of those.
bool isPlainDataType(const slang::ast::Type &type) {
  const slang::ast::Type &canonical = type.getCanonicalType();
  if (canonical.isIntegral() || canonical.isFloating() || canonical.isEvent() ||
      canonical.isString())
    return true;
  if (canonical.kind == slang::ast::SymbolKind::FixedSizeUnpackedArrayType)
    return isPlainDataType(
        canonical.as<slang::ast::FixedSizeUnpackedArrayType>().elementType);
  if (canonical.kind == slang::ast::SymbolKind::UnpackedStructType)
    return llvm::all_of(canonical.as<slang::ast::UnpackedStructType>().fields,
                        [](const slang::ast::FieldSymbol *field) {
                          return isPlainDataType(field->getType());
                        });
  return false;
}

/// Whether `value` holds a string in an unpacked aggregate.
bool holdsNestedString(const slang::ConstantValue &value) {
  return value.isUnpacked() &&
         llvm::any_of(value.elements(), [](const slang::ConstantValue &item) {
           return item.isString() || holdsNestedString(item);
         });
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
  if (!holdsNestedString(value))
    return formatDataConstant(value, twoState);
  std::string text = "[";
  for (auto [index, item] : llvm::enumerate(value.elements())) {
    if (index != 0)
      text += ',';
    text += formatMemberDefault(item, twoState, /*nested=*/true);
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

slangir::ArgumentDirection
convertEnum(slang::ast::ArgumentDirection direction) {
  switch (direction) {
  case slang::ast::ArgumentDirection::In:
    return slangir::ArgumentDirection::In;
  case slang::ast::ArgumentDirection::Out:
    return slangir::ArgumentDirection::Out;
  case slang::ast::ArgumentDirection::InOut:
    return slangir::ArgumentDirection::InOut;
  case slang::ast::ArgumentDirection::Ref:
    return slangir::ArgumentDirection::Ref;
  }
  llvm_unreachable("unknown slang argument direction");
}

slangir::DriveStrength convertEnum(slang::ast::DriveStrength strength) {
  switch (strength) {
  case slang::ast::DriveStrength::Supply:
    return slangir::DriveStrength::Supply;
  case slang::ast::DriveStrength::Strong:
    return slangir::DriveStrength::Strong;
  case slang::ast::DriveStrength::Pull:
    return slangir::DriveStrength::Pull;
  case slang::ast::DriveStrength::Weak:
    return slangir::DriveStrength::Weak;
  case slang::ast::DriveStrength::HighZ:
    return slangir::DriveStrength::HighZ;
  }
  llvm_unreachable("unknown slang drive strength");
}

slangir::ChargeStrength convertEnum(slang::ast::ChargeStrength strength) {
  switch (strength) {
  case slang::ast::ChargeStrength::Small:
    return slangir::ChargeStrength::Small;
  case slang::ast::ChargeStrength::Medium:
    return slangir::ChargeStrength::Medium;
  case slang::ast::ChargeStrength::Large:
    return slangir::ChargeStrength::Large;
  }
  llvm_unreachable("unknown slang charge strength");
}

slangir::DefinitionKind convertEnum(slang::ast::DefinitionKind kind) {
  switch (kind) {
  case slang::ast::DefinitionKind::Module:
    return slangir::DefinitionKind::Module;
  case slang::ast::DefinitionKind::Interface:
    return slangir::DefinitionKind::Interface;
  case slang::ast::DefinitionKind::Program:
    return slangir::DefinitionKind::Program;
  }
  llvm_unreachable("unknown slang definition kind");
}

slangir::ProceduralBlockKind convertEnum(slang::ast::ProceduralBlockKind kind) {
  switch (kind) {
  case slang::ast::ProceduralBlockKind::Initial:
    return slangir::ProceduralBlockKind::Initial;
  case slang::ast::ProceduralBlockKind::Final:
    return slangir::ProceduralBlockKind::Final;
  case slang::ast::ProceduralBlockKind::Always:
    return slangir::ProceduralBlockKind::Always;
  case slang::ast::ProceduralBlockKind::AlwaysComb:
    return slangir::ProceduralBlockKind::AlwaysComb;
  case slang::ast::ProceduralBlockKind::AlwaysLatch:
    return slangir::ProceduralBlockKind::AlwaysLatch;
  case slang::ast::ProceduralBlockKind::AlwaysFF:
    return slangir::ProceduralBlockKind::AlwaysFF;
  }
  llvm_unreachable("unknown slang procedural block kind");
}

slangir::StatementBlockKind convertEnum(slang::ast::StatementBlockKind kind) {
  switch (kind) {
  case slang::ast::StatementBlockKind::Sequential:
    return slangir::StatementBlockKind::Sequential;
  case slang::ast::StatementBlockKind::JoinAll:
    return slangir::StatementBlockKind::JoinAll;
  case slang::ast::StatementBlockKind::JoinAny:
    return slangir::StatementBlockKind::JoinAny;
  case slang::ast::StatementBlockKind::JoinNone:
    return slangir::StatementBlockKind::JoinNone;
  }
  llvm_unreachable("unknown slang statement block kind");
}

slangir::SubroutineKind convertEnum(slang::ast::SubroutineKind kind) {
  switch (kind) {
  case slang::ast::SubroutineKind::Function:
    return slangir::SubroutineKind::Function;
  case slang::ast::SubroutineKind::Task:
    return slangir::SubroutineKind::Task;
  }
  llvm_unreachable("unknown slang subroutine kind");
}

slangir::UnaryOperator convertEnum(slang::ast::UnaryOperator op) {
  static_assert(static_cast<int>(slang::ast::UnaryOperator::Plus) == 0 &&
                static_cast<int>(slang::ast::UnaryOperator::Postdecrement) ==
                    13);
#define MAP_UNARY(Name)                                                        \
  case slang::ast::UnaryOperator::Name:                                        \
    return slangir::UnaryOperator::Name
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

slangir::BinaryOperator convertEnum(slang::ast::BinaryOperator op) {
  static_assert(static_cast<int>(slang::ast::BinaryOperator::Add) == 0 &&
                static_cast<int>(slang::ast::BinaryOperator::Power) == 27);
#define MAP_BINARY(Name)                                                       \
  case slang::ast::BinaryOperator::Name:                                       \
    return slangir::BinaryOperator::Name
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

slangir::UniquePriorityCheck
convertEnum(slang::ast::UniquePriorityCheck check) {
  static_assert(static_cast<int>(slang::ast::UniquePriorityCheck::None) == 0 &&
                static_cast<int>(slang::ast::UniquePriorityCheck::Priority) ==
                    3);
  return static_cast<slangir::UniquePriorityCheck>(static_cast<int>(check));
}

slangir::CaseCondition
convertEnum(slang::ast::CaseStatementCondition condition) {
  static_assert(
      static_cast<int>(slang::ast::CaseStatementCondition::Normal) == 0 &&
      static_cast<int>(slang::ast::CaseStatementCondition::Inside) == 3);
  return static_cast<slangir::CaseCondition>(static_cast<int>(condition));
}

slangir::AssertionKind convertEnum(slang::ast::AssertionKind kind) {
  static_assert(static_cast<int>(slang::ast::AssertionKind::Assert) == 0 &&
                static_cast<int>(slang::ast::AssertionKind::Expect) == 5);
  return static_cast<slangir::AssertionKind>(static_cast<int>(kind));
}

slangir::CoverageBinKind
convertEnum(slang::ast::CoverageBinSymbol::BinKind kind) {
  static_assert(static_cast<int>(slang::ast::CoverageBinSymbol::Bins) == 0 &&
                static_cast<int>(slang::ast::CoverageBinSymbol::IgnoreBins) ==
                    2);
  return static_cast<slangir::CoverageBinKind>(static_cast<int>(kind));
}

slangir::EdgeKind convertEnum(slang::ast::EdgeKind edge) {
  switch (edge) {
  case slang::ast::EdgeKind::None:
    return slangir::EdgeKind::None;
  case slang::ast::EdgeKind::PosEdge:
    return slangir::EdgeKind::PosEdge;
  case slang::ast::EdgeKind::NegEdge:
    return slangir::EdgeKind::NegEdge;
  case slang::ast::EdgeKind::BothEdges:
    return slangir::EdgeKind::BothEdges;
  }
  llvm_unreachable("unknown slang edge kind");
}

slangir::RangeSelectionKind convertEnum(slang::ast::RangeSelectionKind kind) {
  static_assert(static_cast<int>(slang::ast::RangeSelectionKind::Simple) == 0 &&
                static_cast<int>(slang::ast::RangeSelectionKind::IndexedDown) ==
                    2);
  return static_cast<slangir::RangeSelectionKind>(static_cast<int>(kind));
}

slangir::VariableLifetime convertEnum(slang::ast::VariableLifetime lifetime) {
  static_assert(static_cast<int>(slang::ast::VariableLifetime::Automatic) ==
                    0 &&
                static_cast<int>(slang::ast::VariableLifetime::Static) == 1);
  return static_cast<slangir::VariableLifetime>(static_cast<int>(lifetime));
}

slangir::Visibility convertEnum(slang::ast::Visibility visibility) {
  static_assert(static_cast<int>(slang::ast::Visibility::Public) == 0 &&
                static_cast<int>(slang::ast::Visibility::Local) == 2);
  return static_cast<slangir::Visibility>(static_cast<int>(visibility));
}

slangir::RandMode convertEnum(slang::ast::RandMode mode) {
  static_assert(static_cast<int>(slang::ast::RandMode::None) == 0 &&
                static_cast<int>(slang::ast::RandMode::RandC) == 2);
  return static_cast<slangir::RandMode>(static_cast<int>(mode));
}

slangir::IntegralFlavor convertEnum(slang::ast::ScalarType::Kind kind) {
  switch (kind) {
  case slang::ast::ScalarType::Bit:
    return slangir::IntegralFlavor::Bit;
  case slang::ast::ScalarType::Logic:
    return slangir::IntegralFlavor::Logic;
  case slang::ast::ScalarType::Reg:
    return slangir::IntegralFlavor::Reg;
  }
  llvm_unreachable("unknown slang scalar type");
}

slangir::IntegralFlavor
convertEnum(slang::ast::PredefinedIntegerType::Kind kind) {
  switch (kind) {
  case slang::ast::PredefinedIntegerType::ShortInt:
    return slangir::IntegralFlavor::ShortInt;
  case slang::ast::PredefinedIntegerType::Int:
    return slangir::IntegralFlavor::Int;
  case slang::ast::PredefinedIntegerType::LongInt:
    return slangir::IntegralFlavor::LongInt;
  case slang::ast::PredefinedIntegerType::Byte:
    return slangir::IntegralFlavor::Byte;
  case slang::ast::PredefinedIntegerType::Integer:
    return slangir::IntegralFlavor::Integer;
  case slang::ast::PredefinedIntegerType::Time:
    return slangir::IntegralFlavor::Time;
  }
  llvm_unreachable("unknown slang predefined integer type");
}

slangir::NetKind convertEnum(slang::ast::NetType::NetKind kind) {
  static_assert(static_cast<int>(slang::ast::NetType::Unknown) == 0 &&
                static_cast<int>(slang::ast::NetType::UserDefined) == 14);
  return static_cast<slangir::NetKind>(static_cast<int>(kind));
}

slangir::CoverageTransitionRepeatKind
convertEnum(slang::ast::CoverageBinSymbol::TransRangeList::RepeatKind kind) {
  using Source = slang::ast::CoverageBinSymbol::TransRangeList;
  static_assert(static_cast<int>(Source::None) == 0 &&
                static_cast<int>(Source::Consecutive) == 1 &&
                static_cast<int>(Source::Nonconsecutive) == 2 &&
                static_cast<int>(Source::GoTo) == 3);
  return static_cast<slangir::CoverageTransitionRepeatKind>(
      static_cast<int>(kind));
}

slangir::NetExpansionHint
convertEnum(slang::ast::NetSymbol::ExpansionHint hint) {
  static_assert(static_cast<int>(slang::ast::NetSymbol::None) == 0 &&
                static_cast<int>(slang::ast::NetSymbol::Vectored) == 1 &&
                static_cast<int>(slang::ast::NetSymbol::Scalared) == 2);
  return static_cast<slangir::NetExpansionHint>(static_cast<int>(hint));
}

slangir::AssertionUnaryOperator
convertEnum(slang::ast::UnaryAssertionOperator op) {
  static_assert(
      static_cast<int>(slang::ast::UnaryAssertionOperator::Not) == 0 &&
      static_cast<int>(slang::ast::UnaryAssertionOperator::SEventually) == 6);
  return static_cast<slangir::AssertionUnaryOperator>(static_cast<int>(op));
}

slangir::AssertionBinaryOperator
convertEnum(slang::ast::BinaryAssertionOperator op) {
  static_assert(
      static_cast<int>(slang::ast::BinaryAssertionOperator::And) == 0 &&
      static_cast<int>(
          slang::ast::BinaryAssertionOperator::NonOverlappedFollowedBy) == 14);
  return static_cast<slangir::AssertionBinaryOperator>(static_cast<int>(op));
}

slangir::SequenceRepetitionKind
convertEnum(slang::ast::SequenceRepetition::Kind kind) {
  static_assert(static_cast<int>(slang::ast::SequenceRepetition::Consecutive) ==
                    0 &&
                static_cast<int>(slang::ast::SequenceRepetition::GoTo) == 2);
  return static_cast<slangir::SequenceRepetitionKind>(static_cast<int>(kind));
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
      result = slangir::TimeType::get(context);
      break;
    }
    auto range = type.getFixedRange();
    result = slangir::IntegralType::get(
        context, type.getBitWidth(), type.isSigned(),
        !twoState && type.isFourState(), range.left, range.right,
        convertEnum(integer.integerKind));
    break;
  }
  case SK::ScalarType: {
    auto range = type.getFixedRange();
    result = slangir::IntegralType::get(
        context, type.getBitWidth(), type.isSigned(),
        !twoState && type.isFourState(), range.left, range.right,
        convertEnum(type.as<slang::ast::ScalarType>().scalarKind));
    break;
  }
  case SK::FloatingType: {
    const auto &floating = type.as<slang::ast::FloatingType>();
    switch (floating.floatKind) {
    case slang::ast::FloatingType::Real:
      result = slangir::RealType::get(context);
      break;
    case slang::ast::FloatingType::ShortReal:
      result = slangir::ShortRealType::get(context);
      break;
    case slang::ast::FloatingType::RealTime:
      result = slangir::RealtimeType::get(context);
      break;
    }
    break;
  }
  case SK::EnumType: {
    const auto &enumeration = type.as<slang::ast::EnumType>();
    std::string name = type.getHierarchicalPath();
    if (name.empty())
      name = ("$anon.enum." + std::to_string(enumeration.systemId));
    result = slangir::EnumType::get(context, StringAttr::get(context, name),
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
    result = slangir::PackedArrayType::get(context, convert(array.elementType),
                                           array.range.left, array.range.right);
    break;
  }
  case SK::FixedSizeUnpackedArrayType: {
    const auto &array = type.as<slang::ast::FixedSizeUnpackedArrayType>();
    result =
        slangir::UnpackedArrayType::get(context, convert(array.elementType),
                                        array.range.left, array.range.right);
    break;
  }
  case SK::DynamicArrayType: {
    const auto &array = type.as<slang::ast::DynamicArrayType>();
    result =
        slangir::DynamicArrayType::get(context, convert(array.elementType));
    break;
  }
  case SK::DPIOpenArrayType: {
    const auto &array = type.as<slang::ast::DPIOpenArrayType>();
    result = slangir::OpenArrayType::get(context, convert(array.elementType),
                                         array.isPacked);
    break;
  }
  case SK::AssociativeArrayType: {
    const auto &array = type.as<slang::ast::AssociativeArrayType>();
    Type indexType = array.indexType ? convert(*array.indexType)
                                     : Type(slangir::UntypedType::get(context));
    result = slangir::AssociativeArrayType::get(
        context, convert(array.elementType), indexType,
        array.hasWildcardIndexType());
    break;
  }
  case SK::QueueType: {
    const auto &queue = type.as<slang::ast::QueueType>();
    result = slangir::QueueType::get(context, convert(queue.elementType),
                                     queue.maxBound);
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
            initializer && isPlainDataType(field.getType())) {
          slang::ast::EvalContext evalContext(field);
          if (slang::ConstantValue value = initializer->eval(evalContext))
            entries.push_back(NamedAttribute(
                StringAttr::get(context, "initializer"),
                StringAttr::get(context,
                                formatMemberDefault(value, twoState))));
        }
      fields.push_back(DictionaryAttr::get(context, entries));
    }
    result = slangir::AggregateType::get(
        context, StringAttr::get(context, name), isPacked, isUnion, isTagged,
        isSigned, isFourState, isSoft, bitWidth, selectableWidth,
        bitstreamWidth, tagBits, ArrayAttr::get(context, fields));
    break;
  }
  case SK::ClassType: {
    result = slangir::ClassHandleType::get(
        context, buildSymbolReference(type.as<slang::ast::ClassType>()));
    break;
  }
  case SK::CovergroupType: {
    result = slangir::CovergroupHandleType::get(
        context, buildSymbolReference(type.as<slang::ast::CovergroupType>()));
    break;
  }
  case SK::VoidType:
    result = slangir::VoidType::get(context);
    break;
  case SK::NullType:
    result = slangir::NullType::get(context);
    break;
  case SK::CHandleType:
    result = slangir::ChandleType::get(context);
    break;
  case SK::StringType:
    result = slangir::StringType::get(context);
    break;
  case SK::EventType:
    result = slangir::EventType::get(context);
    break;
  case SK::UnboundedType:
    result = slangir::UnboundedType::get(context);
    break;
  case SK::TypeRefType:
    result = slangir::TypeReferenceType::get(context);
    break;
  case SK::UntypedType:
    result = slangir::UntypedType::get(context);
    break;
  case SK::SequenceType:
    result = slangir::SequenceType::get(context);
    break;
  case SK::PropertyType:
    result = slangir::PropertyType::get(context);
    break;
  case SK::VirtualInterfaceType: {
    const auto &interface = type.as<slang::ast::VirtualInterfaceType>();
    std::string_view modport =
        interface.modport ? interface.modport->name : std::string_view();
    SymbolRefAttr interfaceIdentity =
        getVirtualInterfaceIdentity(interface.iface.body, interface.iface);
    result = slangir::VirtualInterfaceType::get(
        context, interfaceIdentity, StringAttr::get(context, modport));
    break;
  }
  case SK::ErrorType:
    // Slang uses ErrorType in declarations that it type-checks but does not
    // elaborate, such as parameter-dependent members of an uninstantiated
    // definition. Preserve that unavailable type without treating it as an
    // error in the selected design. Invalid* nodes reached in elaborated
    // code are diagnosed separately by recordInvalidNode.
    result = slangir::ErrorType::get(context, /*invalid=*/false);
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
