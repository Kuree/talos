//===- FrontendTypes.cpp - Talos SV dialect types and enumerations --------===//
//
// SlangTypeConverter's members, the conversions of slang enumerations to the
// Talos dialect's, and the type predicates several importer files share.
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
  switch (check) {
  case slang::ast::UniquePriorityCheck::None:
    return ir::SVUniquePriorityCheck::None;
  case slang::ast::UniquePriorityCheck::Unique:
    return ir::SVUniquePriorityCheck::Unique;
  case slang::ast::UniquePriorityCheck::Unique0:
    return ir::SVUniquePriorityCheck::Unique0;
  case slang::ast::UniquePriorityCheck::Priority:
    return ir::SVUniquePriorityCheck::Priority;
  }
  llvm_unreachable("unknown slang unique/priority check");
}

ir::SVCaseCondition convertEnum(slang::ast::CaseStatementCondition condition) {
  switch (condition) {
  case slang::ast::CaseStatementCondition::Normal:
    return ir::SVCaseCondition::Normal;
  case slang::ast::CaseStatementCondition::WildcardXOrZ:
    return ir::SVCaseCondition::WildcardXOrZ;
  case slang::ast::CaseStatementCondition::WildcardJustZ:
    return ir::SVCaseCondition::WildcardJustZ;
  case slang::ast::CaseStatementCondition::Inside:
    return ir::SVCaseCondition::Inside;
  }
  llvm_unreachable("unknown slang case condition");
}

ir::SVValueRangeKind convertEnum(slang::ast::ValueRangeKind kind) {
  switch (kind) {
  case slang::ast::ValueRangeKind::Simple:
    return ir::SVValueRangeKind::Simple;
  case slang::ast::ValueRangeKind::AbsoluteTolerance:
    return ir::SVValueRangeKind::AbsoluteTolerance;
  case slang::ast::ValueRangeKind::RelativeTolerance:
    return ir::SVValueRangeKind::RelativeTolerance;
  }
  llvm_unreachable("unknown slang value range kind");
}

ir::SVAssertionKind convertEnum(slang::ast::AssertionKind kind) {
  switch (kind) {
  case slang::ast::AssertionKind::Assert:
    return ir::SVAssertionKind::Assert;
  case slang::ast::AssertionKind::Assume:
    return ir::SVAssertionKind::Assume;
  case slang::ast::AssertionKind::CoverProperty:
    return ir::SVAssertionKind::CoverProperty;
  case slang::ast::AssertionKind::CoverSequence:
    return ir::SVAssertionKind::CoverSequence;
  case slang::ast::AssertionKind::Restrict:
    return ir::SVAssertionKind::Restrict;
  case slang::ast::AssertionKind::Expect:
    return ir::SVAssertionKind::Expect;
  }
  llvm_unreachable("unknown slang assertion kind");
}

ir::SVCoverageBinKind convertEnum(slang::ast::CoverageBinSymbol::BinKind kind) {
  switch (kind) {
  case slang::ast::CoverageBinSymbol::Bins:
    return ir::SVCoverageBinKind::Bins;
  case slang::ast::CoverageBinSymbol::IllegalBins:
    return ir::SVCoverageBinKind::IllegalBins;
  case slang::ast::CoverageBinSymbol::IgnoreBins:
    return ir::SVCoverageBinKind::IgnoreBins;
  }
  llvm_unreachable("unknown slang coverage bin kind");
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
  switch (kind) {
  case slang::ast::RangeSelectionKind::Simple:
    return ir::SVRangeSelectionKind::Simple;
  case slang::ast::RangeSelectionKind::IndexedUp:
    return ir::SVRangeSelectionKind::IndexedUp;
  case slang::ast::RangeSelectionKind::IndexedDown:
    return ir::SVRangeSelectionKind::IndexedDown;
  }
  llvm_unreachable("unknown slang range selection kind");
}

ir::SVVariableLifetime convertEnum(slang::ast::VariableLifetime lifetime) {
  switch (lifetime) {
  case slang::ast::VariableLifetime::Automatic:
    return ir::SVVariableLifetime::Automatic;
  case slang::ast::VariableLifetime::Static:
    return ir::SVVariableLifetime::Static;
  }
  llvm_unreachable("unknown slang variable lifetime");
}

ir::SVVisibility convertEnum(slang::ast::Visibility visibility) {
  switch (visibility) {
  case slang::ast::Visibility::Public:
    return ir::SVVisibility::Public;
  case slang::ast::Visibility::Protected:
    return ir::SVVisibility::Protected;
  case slang::ast::Visibility::Local:
    return ir::SVVisibility::Local;
  }
  llvm_unreachable("unknown slang visibility");
}

ir::SVRandMode convertEnum(slang::ast::RandMode mode) {
  switch (mode) {
  case slang::ast::RandMode::None:
    return ir::SVRandMode::None;
  case slang::ast::RandMode::Rand:
    return ir::SVRandMode::Rand;
  case slang::ast::RandMode::RandC:
    return ir::SVRandMode::RandC;
  }
  llvm_unreachable("unknown slang rand mode");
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
  switch (kind) {
  case slang::ast::NetType::Unknown:
    return ir::SVNetKind::Unknown;
  case slang::ast::NetType::Wire:
    return ir::SVNetKind::Wire;
  case slang::ast::NetType::WAnd:
    return ir::SVNetKind::WAnd;
  case slang::ast::NetType::WOr:
    return ir::SVNetKind::WOr;
  case slang::ast::NetType::Tri:
    return ir::SVNetKind::Tri;
  case slang::ast::NetType::TriAnd:
    return ir::SVNetKind::TriAnd;
  case slang::ast::NetType::TriOr:
    return ir::SVNetKind::TriOr;
  case slang::ast::NetType::Tri0:
    return ir::SVNetKind::Tri0;
  case slang::ast::NetType::Tri1:
    return ir::SVNetKind::Tri1;
  case slang::ast::NetType::TriReg:
    return ir::SVNetKind::TriReg;
  case slang::ast::NetType::Supply0:
    return ir::SVNetKind::Supply0;
  case slang::ast::NetType::Supply1:
    return ir::SVNetKind::Supply1;
  case slang::ast::NetType::UWire:
    return ir::SVNetKind::UWire;
  case slang::ast::NetType::Interconnect:
    return ir::SVNetKind::Interconnect;
  case slang::ast::NetType::UserDefined:
    return ir::SVNetKind::UserDefined;
  }
  llvm_unreachable("unknown slang net kind");
}

ir::SVCoverageTransitionRepeatKind
convertEnum(slang::ast::CoverageBinSymbol::TransRangeList::RepeatKind kind) {
  using Source = slang::ast::CoverageBinSymbol::TransRangeList;
  switch (kind) {
  case Source::None:
    return ir::SVCoverageTransitionRepeatKind::None;
  case Source::Consecutive:
    return ir::SVCoverageTransitionRepeatKind::Consecutive;
  case Source::Nonconsecutive:
    return ir::SVCoverageTransitionRepeatKind::Nonconsecutive;
  case Source::GoTo:
    return ir::SVCoverageTransitionRepeatKind::GoTo;
  }
  llvm_unreachable("unknown slang transition repeat kind");
}

ir::SVNetExpansionHint convertEnum(slang::ast::NetSymbol::ExpansionHint hint) {
  switch (hint) {
  case slang::ast::NetSymbol::None:
    return ir::SVNetExpansionHint::None;
  case slang::ast::NetSymbol::Vectored:
    return ir::SVNetExpansionHint::Vectored;
  case slang::ast::NetSymbol::Scalared:
    return ir::SVNetExpansionHint::Scalared;
  }
  llvm_unreachable("unknown slang net expansion hint");
}

ir::SVAssertionUnaryOperator
convertEnum(slang::ast::UnaryAssertionOperator op) {
  switch (op) {
  case slang::ast::UnaryAssertionOperator::Not:
    return ir::SVAssertionUnaryOperator::Not;
  case slang::ast::UnaryAssertionOperator::NextTime:
    return ir::SVAssertionUnaryOperator::NextTime;
  case slang::ast::UnaryAssertionOperator::SNextTime:
    return ir::SVAssertionUnaryOperator::SNextTime;
  case slang::ast::UnaryAssertionOperator::Always:
    return ir::SVAssertionUnaryOperator::Always;
  case slang::ast::UnaryAssertionOperator::SAlways:
    return ir::SVAssertionUnaryOperator::SAlways;
  case slang::ast::UnaryAssertionOperator::Eventually:
    return ir::SVAssertionUnaryOperator::Eventually;
  case slang::ast::UnaryAssertionOperator::SEventually:
    return ir::SVAssertionUnaryOperator::SEventually;
  }
  llvm_unreachable("unknown slang unary assertion operator");
}

ir::SVAssertionBinaryOperator
convertEnum(slang::ast::BinaryAssertionOperator op) {
  switch (op) {
  case slang::ast::BinaryAssertionOperator::And:
    return ir::SVAssertionBinaryOperator::And;
  case slang::ast::BinaryAssertionOperator::Or:
    return ir::SVAssertionBinaryOperator::Or;
  case slang::ast::BinaryAssertionOperator::Intersect:
    return ir::SVAssertionBinaryOperator::Intersect;
  case slang::ast::BinaryAssertionOperator::Throughout:
    return ir::SVAssertionBinaryOperator::Throughout;
  case slang::ast::BinaryAssertionOperator::Within:
    return ir::SVAssertionBinaryOperator::Within;
  case slang::ast::BinaryAssertionOperator::Iff:
    return ir::SVAssertionBinaryOperator::Iff;
  case slang::ast::BinaryAssertionOperator::Until:
    return ir::SVAssertionBinaryOperator::Until;
  case slang::ast::BinaryAssertionOperator::SUntil:
    return ir::SVAssertionBinaryOperator::SUntil;
  case slang::ast::BinaryAssertionOperator::UntilWith:
    return ir::SVAssertionBinaryOperator::UntilWith;
  case slang::ast::BinaryAssertionOperator::SUntilWith:
    return ir::SVAssertionBinaryOperator::SUntilWith;
  case slang::ast::BinaryAssertionOperator::Implies:
    return ir::SVAssertionBinaryOperator::Implies;
  case slang::ast::BinaryAssertionOperator::OverlappedImplication:
    return ir::SVAssertionBinaryOperator::OverlappedImplication;
  case slang::ast::BinaryAssertionOperator::NonOverlappedImplication:
    return ir::SVAssertionBinaryOperator::NonOverlappedImplication;
  case slang::ast::BinaryAssertionOperator::OverlappedFollowedBy:
    return ir::SVAssertionBinaryOperator::OverlappedFollowedBy;
  case slang::ast::BinaryAssertionOperator::NonOverlappedFollowedBy:
    return ir::SVAssertionBinaryOperator::NonOverlappedFollowedBy;
  }
  llvm_unreachable("unknown slang binary assertion operator");
}

ir::SVSequenceRepetitionKind
convertEnum(slang::ast::SequenceRepetition::Kind kind) {
  switch (kind) {
  case slang::ast::SequenceRepetition::Consecutive:
    return ir::SVSequenceRepetitionKind::Consecutive;
  case slang::ast::SequenceRepetition::Nonconsecutive:
    return ir::SVSequenceRepetitionKind::Nonconsecutive;
  case slang::ast::SequenceRepetition::GoTo:
    return ir::SVSequenceRepetitionKind::GoTo;
  }
  llvm_unreachable("unknown slang sequence repetition kind");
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
