//===- LowerUnitDisplaySystemCalls.cpp - Lower display semantics --------===//
#include "llvm/Support/SaveAndRestore.h"

#include "ContainerElementDescriptor.h"
#include "LowerUnit.h"
#include "PrepareCaptures.h"

#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/OutputItemFlags.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"

#include <cctype>
#include <limits>
#include <optional>
#include <string>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

namespace {

bool isUnpackedAggregateType(Type type) {
  return isa<sim::UnpackedArrayType, sim::UnpackedStructType,
             sim::UnpackedUnionType>(type);
}

// Escape the characters a generated format string would otherwise interpret.
void appendFormatText(std::string &format, StringRef text) {
  for (char character : text) {
    if (character == '%')
      format.push_back('%');
    format.push_back(character);
  }
}

/// The `#simulation.enum_format` of source enum type `type` in `formats`.
sim::EnumFormatAttr findEnumFormat(ArrayAttr formats, Type type) {
  if (!formats || !isa_and_nonnull<semantic::EnumType>(type))
    return {};
  for (Attribute attribute : formats)
    if (auto format = dyn_cast<sim::EnumFormatAttr>(attribute);
        format && format.getType() == type)
      return format;
  return {};
}

/// Whether the IEEE 1800-2023 21.2.1.6 rendering of a source type needs
/// names only the source type has: structure members, enum names, or a
/// chandle or event, which the runtime's container rendering cannot know. An
/// index that is an array of signed elements needs it too, since the flag of
/// a container item only gives the sign of the elements.
bool needsSourcePattern(Type type) {
  if (!type)
    return false;
  if (isa<semantic::EnumType, semantic::SourceAggregateType,
          semantic::ChandleType, semantic::EventType>(type))
    return true;
  if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type))
    return needsSourcePattern(array.getElementType());
  if (auto array = dyn_cast<semantic::UnpackedArrayType>(type))
    return needsSourcePattern(array.getElementType());
  if (auto queue = dyn_cast<semantic::QueueType>(type))
    return needsSourcePattern(queue.getElementType());
  if (auto array = dyn_cast<semantic::DynArrayType>(type))
    return needsSourcePattern(array.getElementType());
  if (auto assoc = dyn_cast<semantic::AssocArrayType>(type))
    return needsSourcePattern(assoc.getKeyType()) ||
           hasSignedElements(assoc.getKeyType()) ||
           needsSourcePattern(assoc.getElementType());
  return false;
}

/// Whether a container of type `type` holds handles that are bare integers to
/// the runtime, whose null value it cannot tell from 0. The messages of a
/// mailbox are not part of its handle.
bool holdsIdentityHandles(Type type) {
  return type
      .walk<WalkOrder::PreOrder>([](Type nested) {
        if (isa<sim::MailboxType>(nested))
          return WalkResult::skip();
        return isa<sim::ProcessType, sim::VirtualInterfaceType,
                   sim::CovergroupHandleType>(nested)
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      })
      .wasInterrupted();
}

/// Whether `conversion` can print a value of type `type` as far as that is an
/// unpacked aggregate: %p prints any, %s an array of characters, and %u and %z
/// a structure or union (IEEE 1800-2023 21.2.1.1, 21.2.1.6, 21.2.1.7).
bool canConvertAggregate(Type type, char conversion) {
  if (conversion == 'p')
    return true;
  auto isCharacter = [](Type element) {
    return sim::getPackedScalarType(element) &&
           sim::getPackedWidth(element) == 8u;
  };
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return conversion == 's' && isCharacter(array.getElementType());
  if (auto array = dyn_cast<sim::DynamicArrayType>(type))
    return conversion == 's' && isCharacter(array.getElementType());
  if (auto queue = dyn_cast<sim::QueueType>(type))
    return conversion == 's' && isCharacter(queue.getElementType());
  if (isa<sim::UnpackedStructType, sim::UnpackedUnionType>(type))
    return conversion == 'u' || conversion == 'z';
  return !isa<sim::AssocArrayType>(type);
}

/// The flags of an output item that is a container of source type `type`.
int32_t getContainerItemFlags(Type type) {
  return TALOS_RT_OUTPUT_ITEM_CONTAINER |
         (type && hasSignedElements(type) ? TALOS_RT_OUTPUT_ITEM_SIGNED : 0);
}

} // namespace

// The decimal exponent, in seconds, of one design-precision tick. %t needs it
// to rescale when $timeformat has overridden the display units.
IntegerAttr UnitLowering::designTimePrecisionExponent() {
  auto design = designOp;
  IntegerAttr precisionFs = design ? design.getTimePrecisionFsAttr() : nullptr;
  if (!precisionFs)
    return {};
  int32_t exponent = -15;
  for (uint64_t scale = precisionFs.getValue().getZExtValue(); scale > 1;
       scale /= 10)
    ++exponent;
  return builder.getI32IntegerAttr(exponent);
}

FailureOr<Value> UnitLowering::currentTimeInUnits(Location location) {
  auto scale = sim::get<sim::metadata::DelayScale>(function);
  if (!scale || !scale.getValue().isStrictlyPositive()) {
    function.emitError("code unit has no valid frozen time scale");
    return failure();
  }
  Type i64 = builder.getI64Type();
  Value context = function.getBody().front().getArgument(0);
  Value now = sim::SimTimeNowOp::create(builder, location, i64, context);
  // IEEE 1800-2017 20.3.1: $time returns the precision-tick count scaled to the
  // enclosing scope's time unit and rounded, rather than truncated, to an
  // integer.
  Value scaleValue = arith::ConstantOp::create(builder, location, i64, scale);
  Value quotient = arith::DivUIOp::create(builder, location, now, scaleValue);
  Value remainder = arith::RemUIOp::create(builder, location, now, scaleValue);
  uint64_t ticks = scale.getValue().getZExtValue();
  Value halfway = arith::ConstantOp::create(
      builder, location, i64, builder.getI64IntegerAttr(ticks / 2 + ticks % 2));
  Value increment = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::uge, remainder, halfway);
  Value extended = arith::ExtUIOp::create(builder, location, i64, increment);
  return arith::AddIOp::create(builder, location, quotient, extended)
      .getResult();
}

LogicalResult UnitLowering::emitTerminationDiagnostic(StringRef name,
                                                      Value verbosity,
                                                      Location location) {
  // IEEE 1800-2017 20.2, Table 20-1: verbosity 0 prints nothing, and 1 and 2
  // print the simulation time and the location of the call. The extra memory
  // and CPU statistics 2 asks for have no defined content and no source in the
  // runtime, so 2 prints what 1 does.
  APInt folded;
  bool isConstant = matchPattern(verbosity, m_ConstantInt(&folded));
  if (isConstant && folded.isZero())
    return success();

  StringAttr lexicalScope = getUnitDisplayScope();
  if (!lexicalScope) {
    function.emitError("code unit has no lexical scope");
    return failure();
  }

  Block *merge = nullptr;
  if (!isConstant) {
    // A run-time verbosity picks its Table 20-1 row on the way past. Branching
    // rather than selecting a rendered message keeps the diagnostic free of
    // managed string state, which would push the whole design out of native
    // scheduling for the sake of a message that usually is not printed.
    Value zero =
        arith::ConstantOp::create(builder, location, verbosity.getType(),
                                  builder.getZeroAttr(verbosity.getType()));
    Value wanted = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, verbosity, zero);
    Block *report = addBlock();
    merge = addBlock();
    cf::CondBranchOp::create(builder, location, wanted, report, ValueRange{},
                             merge, ValueRange{});
    setCurrent(report);
  }

  // currentTimeInUnits has already rejected a missing or unusable scale.
  FailureOr<Value> time = currentTimeInUnits(location);
  if (failed(time))
    return failure();
  auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);

  std::string file = "<unknown>";
  unsigned line = 0;
  if (auto source = location->findInstanceOf<FileLineColLoc>()) {
    file = source.getFilename().str();
    line = source.getLine();
  }
  // The leading item of a display list is read as the format for the items
  // after it, so the fixed text is escaped and the time becomes its argument.
  std::string format;
  appendFormatText(format, name);
  appendFormatText(format, ": " + file + ":" + std::to_string(line) + ": ");
  format += "simulation time %0t\n";

  // Table 20-1's diagnostic is simulator commentary, not design output, so it
  // joins the severity tasks on standard error rather than in the design's
  // stdout stream.
  Value context = function.getBody().front().getArgument(0);
  Value descriptor = arith::ConstantOp::create(
      builder, location, builder.getI32Type(),
      builder.getI32IntegerAttr(static_cast<int32_t>(0x80000002u)));
  Value text = sim::SimBytesConstantOp::create(builder, location, format);
  sim::SimDisplayOp::create(
      builder, location, context, descriptor, ValueRange{text, *time},
      /*newline=*/false, sim::Radix::Decimal,
      builder.getDenseI32ArrayAttr({0, 0}), lexicalScope, StringAttr{},
      timeMultiplier, designTimePrecisionExponent());
  if (merge) {
    cf::BranchOp::create(builder, location, merge, ValueRange{});
    setCurrent(merge);
  }
  return success();
}

FailureOr<Value> UnitLowering::formatAssignmentPattern(Value value,
                                                       Type semanticType,
                                                       ArrayAttr enumFormats,
                                                       Location location) {
  // The format made here has no conversion that names the scope or prints a
  // time, so a unit that has neither, as the evaluator of a monitored
  // expression, formats as any other.
  auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);
  StringAttr lexicalScope = getUnitDisplayScope();

  std::string format;
  SmallVector<Value> items;
  SmallVector<int32_t> flags;
  // A leading empty format item is what SimStringOutputFormatOp expects to
  // find the designated format in; it is filled in once the walk knows the
  // complete pattern text.
  items.push_back(Value{});
  flags.push_back(TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT);
  auto appendRendered = [&](Value rendered) {
    format.append("%p");
    items.push_back(rendered);
    flags.push_back(TALOS_RT_OUTPUT_ITEM_STRING);
  };

  // IEEE 1800-2023 21.2.1.6: an unpacked type is traversed until a singular
  // type is reached. Structures print their element names, arrays print bare
  // elements, and a union prints only its first declared element. Among the
  // singular elements, a packed structure prints as a named pattern, an enum
  // by its name and a string in quotes.
  std::function<LogicalResult(Value, Type)> traverse =
      [&](Value element, Type source) -> LogicalResult {
    Type type = element.getType();
    auto aggregate = dyn_cast_or_null<semantic::SourceAggregateType>(source);
    // The source type of the member named `name`.
    auto fieldSource = [&](StringAttr name) -> Type {
      if (!aggregate)
        return {};
      for (Attribute attribute : aggregate.getFields()) {
        auto field = dyn_cast<DictionaryAttr>(attribute);
        auto fieldType = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
        if (fieldType && field.get("name") == name)
          return fieldType.getValue();
      }
      return {};
    };
    if (auto unionType = dyn_cast<sim::UnpackedUnionType>(type)) {
      if (unionType.getIsTagged()) {
        FailureOr<Value> rendered =
            formatTaggedUnionPattern(element, source, enumFormats, location);
        if (failed(rendered))
          return failure();
        appendRendered(*rendered);
        return success();
      }
      auto first = unionType.getFields().empty()
                       ? sim::FieldAttr{}
                       : dyn_cast<sim::FieldAttr>(unionType.getFields()[0]);
      if (!first)
        return failure();
      format.append("'{");
      appendFormatText(format, first.getName().getValue());
      format.push_back(':');
      Type fieldType = sim::getAggregateElementType(type, 0);
      if (failed(traverse(sim::SimUnionExtractOp::create(builder, location,
                                                         fieldType, element, 0),
                          fieldSource(first.getName()))))
        return failure();
      format.push_back('}');
      return success();
    }
    if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
      auto structType = dyn_cast<sim::UnpackedStructType>(type);
      ArrayAttr fields = structType ? structType.getFields() : ArrayAttr{};
      Type elementSource;
      if (auto array =
              dyn_cast_or_null<semantic::RangedUnpackedArrayType>(source))
        elementSource = array.getElementType();
      else if (auto array =
                   dyn_cast_or_null<semantic::UnpackedArrayType>(source))
        elementSource = array.getElementType();
      unsigned count = sim::getAggregateNumElements(type);
      format.append("'{");
      for (unsigned index = 0; index != count; ++index) {
        if (index != 0)
          format.append(", ");
        Type memberSource = elementSource;
        if (fields && index < fields.size())
          if (auto field = dyn_cast<sim::FieldAttr>(fields[index])) {
            appendFormatText(format, field.getName().getValue());
            format.push_back(':');
            memberSource = fieldSource(field.getName());
          }
        Type elementType = sim::getAggregateElementType(type, index);
        if (failed(traverse(sim::SimAggregateExtractOp::create(
                                builder, location, elementType, element, index),
                            memberSource)))
          return failure();
      }
      format.push_back('}');
      return success();
    }
    if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(type)) {
      if (needsSourcePattern(source) || holdsIdentityHandles(type)) {
        FailureOr<Value> rendered =
            formatContainerPattern(element, source, enumFormats, location);
        if (failed(rendered))
          return failure();
        appendRendered(*rendered);
        return success();
      }
      format.append("%p");
      items.push_back(element);
      flags.push_back(getContainerItemFlags(source));
      return success();
    }
    if (aggregate && aggregate.getIsPacked() && !aggregate.getIsUnion()) {
      FailureOr<Value> scalar = toPackedScalar(element, location);
      if (failed(scalar))
        return failure();
      format.append("'{");
      for (auto [index, attribute] : llvm::enumerate(aggregate.getFields())) {
        auto field = dyn_cast<DictionaryAttr>(attribute);
        auto name = field ? field.getAs<StringAttr>("name") : StringAttr{};
        auto offset =
            field ? field.getAs<IntegerAttr>("packed_offset") : IntegerAttr{};
        auto memberTypeAttr =
            field ? field.getAs<TypeAttr>("type") : TypeAttr{};
        Type memberSource = memberTypeAttr ? memberTypeAttr.getValue() : Type{};
        FailureOr<Type> memberType =
            memberSource
                ? normalizeSemanticType(memberSource, location, function)
                : FailureOr<Type>(failure());
        std::optional<unsigned> width =
            succeeded(memberType)
                ? sim::getPackedWidth(sim::getPackedScalarType(*memberType))
                : std::nullopt;
        if (!name || !offset || !width)
          return failure();
        if (index != 0)
          format.append(", ");
        appendFormatText(format, name.getValue());
        format.push_back(':');
        Value bits;
        if (auto logic = dyn_cast<sim::LogicType>((*scalar).getType())) {
          bits = sim::SimLogicExtractOp::create(
              builder, location,
              sim::LogicType::get(builder.getContext(), *width), *scalar,
              builder.getI64IntegerAttr(offset.getInt()));
        } else {
          Value shifted = *scalar;
          if (offset.getInt() != 0)
            shifted = arith::ShRUIOp::create(
                builder, location, *scalar,
                arith::ConstantOp::create(
                    builder, location, (*scalar).getType(),
                    builder.getIntegerAttr((*scalar).getType(),
                                           offset.getInt())));
          bits = shifted;
          if (shifted.getType() != builder.getIntegerType(*width))
            bits = arith::TruncIOp::create(
                builder, location, builder.getIntegerType(*width), shifted);
        }
        FailureOr<Value> member = convert(bits, *memberType, false, location);
        if (failed(member) || failed(traverse(*member, memberSource)))
          return failure();
      }
      format.push_back('}');
      return success();
    }
    if (auto enumFormat = findEnumFormat(enumFormats, source)) {
      FailureOr<Value> scalar = toPackedScalar(element, location);
      FailureOr<Value> name =
          succeeded(scalar)
              ? lowerEnumFormatName(*scalar, enumFormat.getValues(),
                                    enumFormat.getNames(), location)
              : FailureOr<Value>(failure());
      if (failed(name))
        return failure();
      format.append("%p");
      items.append({*scalar, *name});
      flags.push_back(
          TALOS_RT_OUTPUT_ITEM_ENUM |
          (isSignedSemanticType(source) ? TALOS_RT_OUTPUT_ITEM_SIGNED : 0));
      return success();
    }
    if (isa<sim::StringType>(type)) {
      format.append("%p");
      items.push_back(element);
      flags.push_back(TALOS_RT_OUTPUT_ITEM_STRING |
                      TALOS_RT_OUTPUT_ITEM_STRING_LITERAL);
      return success();
    }
    if (isa<sim::BoxType>(type)) {
      // The index of an associative array with a wildcard index type keeps its
      // own width in an array of one element (IEEE 1800-2023 7.8.1).
      Value array = sim::SimStringOutputFormatOp::create(
          builder, location, sim::StringType::get(function.getContext()),
          function.getBody().front().getArgument(0),
          ValueRange{sim::SimBytesConstantOp::create(builder, location, "%p"),
                     element},
          sim::Radix::Decimal,
          ArrayRef<int32_t>{TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT,
                            TALOS_RT_OUTPUT_ITEM_CONTAINER},
          lexicalScope, StringAttr{}, timeMultiplier,
          designTimePrecisionExponent());
      Type i64 = builder.getI64Type();
      Value two = arith::ConstantOp::create(builder, location, i64,
                                            builder.getI64IntegerAttr(2));
      Value size =
          sim::SimStringLengthOp::create(builder, location, i64, array);
      Value last = arith::SubIOp::create(builder, location, size, two);
      appendRendered(sim::SimStringSubstrOp::create(
          builder, location, array.getType(), array, two, last));
      return success();
    }
    if (isa<sim::CovergroupHandleType>(type)) {
      Type stringType = sim::StringType::get(function.getContext());
      Value null = sim::SimCovergroupNullOp::create(builder, location, type);
      Value isNull = sim::SimCovergroupEqualOp::create(
          builder, location, builder.getI1Type(), element, null);
      Value nullText = sim::SimStringLiteralOp::create(builder, location,
                                                       stringType, "null");
      Value otherText = sim::SimStringLiteralOp::create(
          builder, location, stringType, "covergroup");
      appendRendered(arith::SelectOp::create(builder, location, isNull,
                                             nullText, otherText));
      return success();
    }
    if (isa<sim::MailboxType, sim::SemaphoreType>(type)) {
      // These are classes (IEEE 1800-2023 15.3, 15.4), and print as the
      // runtime prints them in a container.
      Type stringType = sim::StringType::get(function.getContext());
      Value null = createNullValue(builder, location, type);
      Value isNull =
          isa<sim::MailboxType>(type)
              ? sim::SimMailboxEqualOp::create(builder, location, element, null)
                    .getResult()
              : sim::SimSemaphoreEqualOp::create(builder, location, element,
                                                 null)
                    .getResult();
      Value nullText = sim::SimStringLiteralOp::create(builder, location,
                                                       stringType, "null");
      Value otherText = sim::SimStringLiteralOp::create(builder, location,
                                                        stringType, "<object>");
      appendRendered(arith::SelectOp::create(builder, location, isNull,
                                             nullText, otherText));
      return success();
    }
    if (isa<sim::ChandleType, sim::EventType>(type)) {
      // A chandle or an event has no value spelling of its own; only null
      // is required to print as the word null.
      Type stringType = sim::StringType::get(function.getContext());
      bool event = isa<sim::EventType>(type);
      Value isNull =
          event ? sim::SimEventEqualOp::create(
                      builder, location, builder.getI1Type(), element,
                      sim::SimEventNullOp::create(builder, location, type))
                      .getResult()
                : sim::SimChandleEqualOp::create(
                      builder, location, builder.getI1Type(), element,
                      sim::SimChandleNullOp::create(builder, location))
                      .getResult();
      Value nullText = sim::SimStringLiteralOp::create(builder, location,
                                                       stringType, "null");
      Value otherText = sim::SimStringLiteralOp::create(
          builder, location, stringType, event ? "event" : "chandle");
      appendRendered(arith::SelectOp::create(builder, location, isNull,
                                             nullText, otherText));
      return success();
    }
    format.append("%p");
    if (isa<FloatType>(type)) {
      FailureOr<Value> real =
          convert(element, builder.getF64Type(), false, location);
      if (failed(real))
        return failure();
      items.push_back(*real);
      flags.push_back(TALOS_RT_OUTPUT_ITEM_REAL);
      return success();
    }
    if (isa<sim::ClassHandleType>(type)) {
      items.push_back(element);
      flags.push_back(TALOS_RT_OUTPUT_ITEM_CLASS);
      return success();
    }
    if (isa<sim::ProcessType>(type)) {
      items.push_back(element);
      flags.push_back(TALOS_RT_OUTPUT_ITEM_PROCESS);
      return success();
    }
    if (isa<sim::VirtualInterfaceType>(type)) {
      items.push_back(element);
      flags.push_back(TALOS_RT_OUTPUT_ITEM_VIRTUAL_INTERFACE);
      return success();
    }
    FailureOr<Value> scalar = toPackedScalar(element, location);
    if (failed(scalar))
      return failure();
    items.push_back(*scalar);
    flags.push_back(source && isSignedSemanticType(source)
                        ? TALOS_RT_OUTPUT_ITEM_SIGNED
                        : 0);
    return success();
  };
  if (failed(traverse(value, semanticType)))
    return failure();
  // A value rendered as a whole needs no further formatting.
  if (format == "%p" && flags.back() == TALOS_RT_OUTPUT_ITEM_STRING)
    return items.back();

  items.front() = sim::SimBytesConstantOp::create(builder, location, format);
  return sim::SimStringOutputFormatOp::create(
             builder, location, sim::StringType::get(function.getContext()),
             function.getBody().front().getArgument(0), items,
             sim::Radix::Decimal, flags, lexicalScope, StringAttr{},
             timeMultiplier, designTimePrecisionExponent())
      .getResult();
}

FailureOr<Value> UnitLowering::formatContainerPattern(Value container,
                                                      Type semanticType,
                                                      ArrayAttr enumFormats,
                                                      Location location) {
  // IEEE 1800-2023 21.2.1.6 renders a queue or dynamic array like an
  // unpacked array and an associative array with its index labels. Element
  // names come from the source type, so render each element in turn.
  Type stringType = sim::StringType::get(function.getContext());
  Type i64 = builder.getI64Type();
  auto literal = [&](StringRef text) {
    return sim::SimStringLiteralOp::create(builder, location, stringType, text)
        .getResult();
  };
  auto concat = [&](ValueRange parts) {
    return sim::SimStringConcatOp::create(builder, location, stringType, parts)
        .getResult();
  };
  Block *header = addBlock();
  Block *body = addBlock();
  Block *exit = addBlock();
  exit->addArgument(stringType, location);
  if (auto assoc = dyn_cast<sim::AssocArrayType>(container.getType())) {
    auto source = dyn_cast_or_null<semantic::AssocArrayType>(semanticType);
    if (!source)
      return failure();
    Value noKey = createDefaultValue(builder, location, assoc.getKeyType());
    if (!noKey)
      return failure();
    FailureOr<std::pair<Value, Value>> first = traverseAssoc(
        container, noKey, /*direction=*/1, /*endpoint=*/true, location);
    if (failed(first))
      return failure();
    header->addArgument(assoc.getKeyType(), location);
    header->addArgument(builder.getI1Type(), location);
    header->addArgument(stringType, location);
    header->addArgument(stringType, location);
    cf::BranchOp::create(
        builder, location, header,
        ValueRange{first->first, first->second, literal("'{"), literal("")});
    setCurrent(header);
    cf::CondBranchOp::create(builder, location, header->getArgument(1), body,
                             ValueRange{}, exit,
                             ValueRange{header->getArgument(2)});
    setCurrent(body);
    Value key = header->getArgument(0);
    Value element = sim::SimAssocReadOp::create(
        builder, location, assoc.getElementType(), container, key);
    FailureOr<Value> keyText = formatAssignmentPattern(key, source.getKeyType(),
                                                       enumFormats, location);
    if (failed(keyText))
      return failure();
    FailureOr<Value> elementText = formatAssignmentPattern(
        element, source.getElementType(), enumFormats, location);
    if (failed(elementText))
      return failure();
    Value text = concat({header->getArgument(2), header->getArgument(3),
                         *keyText, literal(":"), *elementText});
    FailureOr<std::pair<Value, Value>> next = traverseAssoc(
        container, key, /*direction=*/1, /*endpoint=*/false, location);
    if (failed(next))
      return failure();
    cf::BranchOp::create(
        builder, location, header,
        ValueRange{next->first, next->second, text, literal(", ")});
  } else {
    Type elementSource;
    if (auto queue = dyn_cast_or_null<semantic::QueueType>(semanticType))
      elementSource = queue.getElementType();
    else if (auto array =
                 dyn_cast_or_null<semantic::DynArrayType>(semanticType))
      elementSource = array.getElementType();
    Type elementType;
    if (auto queue = dyn_cast<sim::QueueType>(container.getType()))
      elementType = queue.getElementType();
    else if (auto array = dyn_cast<sim::DynamicArrayType>(container.getType()))
      elementType = array.getElementType();
    if (!elementSource || !elementType)
      return failure();
    Value size =
        sim::SimContainerSizeOp::create(builder, location, i64, container);
    header->addArgument(i64, location);
    header->addArgument(stringType, location);
    header->addArgument(stringType, location);
    cf::BranchOp::create(
        builder, location, header,
        ValueRange{arith::ConstantOp::create(builder, location, i64,
                                             builder.getI64IntegerAttr(0)),
                   literal("'{"), literal("")});
    setCurrent(header);
    Value index = header->getArgument(0);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ult, index, size);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{header->getArgument(1)});
    setCurrent(body);
    Value element = sim::SimContainerReadOp::create(
        builder, location, elementType, container, index);
    FailureOr<Value> elementText =
        formatAssignmentPattern(element, elementSource, enumFormats, location);
    if (failed(elementText))
      return failure();
    Value text =
        concat({header->getArgument(1), header->getArgument(2), *elementText});
    Value nextIndex = arith::AddIOp::create(
        builder, location, index,
        arith::ConstantOp::create(builder, location, i64,
                                  builder.getI64IntegerAttr(1)));
    cf::BranchOp::create(builder, location, header,
                         ValueRange{nextIndex, text, literal(", ")});
  }
  setCurrent(exit);
  return concat({exit->getArgument(0), literal("}")});
}

FailureOr<std::pair<Value, Value>>
UnitLowering::formatUnpackedAggregateRaw(Value value, Location location,
                                         char mode) {
  Type rootType = value.getType();
  if (!isa<sim::UnpackedStructType, sim::UnpackedUnionType>(rootType))
    return failure();
  auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);
  StringAttr lexicalScope = getUnitDisplayScope();

  Type stringType = sim::StringType::get(function.getContext());
  SmallVector<Value> leaves;

  // IEEE 1800-2017 21.2.1.5 recursively formats unpacked structures in
  // declaration order. Each singular integral leaf owns its own
  // ceil(width/32) record; an untagged union contributes its first member.
  std::function<LogicalResult(Value)> traverse =
      [&](Value element) -> LogicalResult {
    Type type = element.getType();
    if (auto unionType = dyn_cast<sim::UnpackedUnionType>(type)) {
      if (unionType.getIsTagged() || unionType.getFields().empty())
        return failure();
      Type fieldType = sim::getAggregateElementType(type, 0);
      return traverse(sim::SimUnionExtractOp::create(builder, location,
                                                     fieldType, element, 0));
    }
    if (isa<sim::UnpackedStructType>(type)) {
      unsigned count = sim::getAggregateNumElements(type);
      if (count == 0)
        return failure();
      for (unsigned ordinal = 0; ordinal != count; ++ordinal) {
        Type fieldType = sim::getAggregateElementType(type, ordinal);
        Value field = sim::SimAggregateExtractOp::create(
            builder, location, fieldType, element, ordinal);
        if (failed(traverse(field)))
          return failure();
      }
      return success();
    }
    if (!sim::getPackedScalarType(type))
      return failure();
    FailureOr<Value> scalar = toPackedScalar(element, location);
    if (failed(scalar))
      return failure();
    leaves.push_back(*scalar);
    return success();
  };
  if (failed(traverse(value)) || leaves.empty())
    return failure();

  // One formatting call can carry one conversion per scalar leaf. This keeps
  // each leaf's independent raw-word padding while avoiding one managed-string
  // allocation per leaf and a subsequent concatenation at run time.
  auto formatLeaves = [&](char specifier) -> Value {
    std::string format;
    format.reserve(leaves.size() * 2);
    SmallVector<Value> items;
    SmallVector<int32_t> flags;
    items.reserve(leaves.size() + 1);
    flags.assign(leaves.size() + 1, 0);
    flags.front() = TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT;
    for (Value leaf : leaves) {
      format.push_back('%');
      format.push_back(specifier);
      items.push_back(leaf);
    }
    items.insert(items.begin(),
                 sim::SimBytesConstantOp::create(builder, location, format));
    return sim::SimStringOutputFormatOp::create(
               builder, location, stringType,
               function.getBody().front().getArgument(0), items,
               sim::Radix::Decimal, flags, lexicalScope, StringAttr{},
               timeMultiplier, designTimePrecisionExponent())
        .getResult();
  };
  return std::pair<Value, Value>{mode == 'z' ? Value{} : formatLeaves('u'),
                                 mode == 'u' ? Value{} : formatLeaves('z')};
}

FailureOr<Value> UnitLowering::lowerEnumFormatName(Value receiver,
                                                   ArrayAttr values,
                                                   ArrayAttr names,
                                                   Location location) {
  if (!values || values.empty() || !names || values.size() != names.size() ||
      !sim::getPackedScalarType(receiver.getType()))
    return failure();
  Type stringType = sim::StringType::get(function.getContext());
  Value result = sim::SimStringLiteralOp::create(builder, location, stringType,
                                                 builder.getStringAttr(""));
  for (auto [valueAttribute, nameAttribute] : llvm::zip_equal(values, names)) {
    auto frozen = dyn_cast<sim::FrozenConstantAttr>(valueAttribute);
    auto spelling = dyn_cast<StringAttr>(nameAttribute);
    FailureOr<Value> member =
        frozen && frozen.getType() == receiver.getType()
            ? sim::materializeFrozenConstant(builder, location, frozen)
            : FailureOr<Value>(failure());
    if (failed(member) || !spelling)
      return failure();
    FailureOr<Value> equal =
        conditionalEqual(receiver, *member, receiver.getType(), location,
                         /*caseEquality=*/true);
    if (failed(equal))
      return failure();
    Value candidate = sim::SimStringLiteralOp::create(builder, location,
                                                      stringType, spelling);
    result =
        arith::SelectOp::create(builder, location, *equal, candidate, result);
  }
  return result;
}

/// The bytes of a string that lowering made from a constant, such as a cast of
/// a literal or a parameter.
static std::optional<std::string> getConstantText(Value string) {
  if (auto literal = string.getDefiningOp<sim::SimStringLiteralOp>())
    return literal.getValue().str();
  auto conversion = string.getDefiningOp<sim::SimStringFromPackedOp>();
  if (!conversion)
    return std::nullopt;
  // A packed array, as an untyped parameter with a string is, comes from its
  // bits.
  Value input = conversion.getInput();
  if (auto flatten = input.getDefiningOp<sim::SimPackedFlattenOp>())
    if (auto aggregate =
            flatten.getInput().getDefiningOp<sim::SimPackedUnflattenOp>();
        aggregate && aggregate.getInput().getType() == input.getType())
      input = aggregate.getInput();
  // Four-state bits fold to a value and an unknown plane.
  Attribute constant = foldConstantValue(input);
  if (auto planes = dyn_cast_or_null<ArrayAttr>(constant)) {
    auto unknown =
        planes.size() == 2 ? dyn_cast<IntegerAttr>(planes[1]) : IntegerAttr{};
    if (!unknown || !unknown.getValue().isZero())
      return std::nullopt;
    constant = planes[0];
  }
  auto integer = dyn_cast_or_null<IntegerAttr>(constant);
  if (!integer)
    return std::nullopt;
  APInt bits = integer.getValue();
  // IEEE 1800-2023 6.16: the first character is in the most significant byte,
  // and a zero byte is no character of a string.
  std::string text;
  for (unsigned byte = llvm::divideCeil(bits.getBitWidth(), 8); byte-- != 0;) {
    unsigned width = std::min(8u, bits.getBitWidth() - 8 * byte);
    if (uint64_t character = bits.extractBitsAsZExtValue(width, 8 * byte))
      text.push_back(static_cast<char>(character));
  }
  return text;
}

FailureOr<UnitLowering::LoweredOutputList>
UnitLowering::lowerOutputListItems(ArrayRef<Operation *> operations,
                                   bool interpretLiteralsAsFormats,
                                   std::optional<unsigned> designatedFormat,
                                   ArrayRef<char> initialConversions) {
  LoweredOutputList output;
  output.sourceValues.resize(operations.size());
  Type stringType = sim::StringType::get(function.getContext());
  // Track which source operand a statically known format conversion consumes.
  // This lets ordinary/default aggregate output keep its old single pattern
  // string, and lets literal %u or %z build only the representation that can
  // actually be selected. A dynamic format conservatively keeps all three.
  SmallVector<char> pendingConversions(initialConversions);
  // Marks an argument whose text a deferred report has already.
  constexpr char formatted = '-';
  unsigned pendingConversion = 0;
  unsigned monitorIndex = 0;
  bool dynamicFormatOwnsRemainder = false;
  // Whether the format is a constant that is no literal: the frontend checks
  // the types of the arguments only against a literal.
  bool constantFormat = false;

  for (auto [index, child] : llvm::enumerate(operations)) {
    bool isFormat = designatedFormat && index == *designatedFormat;
    char consumingSpecifier = 0;
    if (pendingConversion < pendingConversions.size())
      consumingSpecifier = pendingConversions[pendingConversion++];
    else if (dynamicFormatOwnsRemainder)
      consumingSpecifier = '?';
    // The string of an earlier argument includes this one.
    if (consumingSpecifier == formatted)
      continue;
    bool unconsumed = consumingSpecifier == 0;
    if (isa<semantic::SVEmptyArgumentExpressionOp>(child)) {
      if (isFormat) {
        emitError(getSemanticLocation(child))
            << "format string cannot be omitted";
        return failure();
      }
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_OMITTED);
      continue;
    }
    // The literal null has no type of its own. It prints like a null handle
    // (IEEE 1800-2023 21.2.1.6).
    if (!isFormat && isa<semantic::SVNullLiteralOp>(child)) {
      output.items.push_back(sim::SimStringLiteralOp::create(
          builder, getSemanticLocation(child), stringType,
          builder.getStringAttr("null")));
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_STRING |
                             (consumingSpecifier == '?'
                                  ? TALOS_RT_OUTPUT_ITEM_PATTERN
                                  : 0));
      continue;
    }
    // A string literal consumed by %p prints in quotes (IEEE 1800-2023
    // 21.2.1.6), so it is rendered below rather than passed as text.
    if (auto literal = getOutputLiteral(child);
        literal && (isFormat || interpretLiteralsAsFormats) &&
        (isFormat || consumingSpecifier != 'p')) {
      StringRef format = literal.getConstantValue();
      std::string rewritten;
      if (unconsumed) {
        pendingConversions.clear();
        pendingConversion = 0;
        SmallVector<OutputSpecifier> fields;
        (void)parseOutputConversions(format, pendingConversions, &fields);
        // A monitor compares and prints the same strength text (21.2.3).
        // Leave the other fields of the format, including %% and %m, alone.
        size_t operand = index + 1;
        for (const OutputSpecifier &field : fields) {
          if (field.letter == 'm' || field.letter == 'l')
            continue;
          if (operand == operations.size())
            break;
          if (field.letter == 'v' && showsStrength(operations[operand])) {
            if (rewritten.empty())
              rewritten = format.str();
            rewritten[field.end - 1] = 's';
            pendingConversions[operand - index - 1] = 's';
          }
          ++operand;
        }
        if (!rewritten.empty())
          format = rewritten;
        // The report has the text of the fields with %v as one string, which
        // includes the strengths at evaluation (IEEE 1800-2023 16.4,
        // 21.2.1.4).
        if (deferredReport) {
          size_t copied = 0;
          for (const StrengthField &field :
               getStrengthFields(format, operations.size() - index - 1)) {
            if (!expressionCaptures.contains(
                    operations[index + 1 + field.operand]))
              continue;
            rewritten += format.slice(copied, field.begin);
            rewritten += "%s";
            copied = field.end;
            auto taken = MutableArrayRef(pendingConversions)
                             .slice(field.operand, field.count);
            llvm::fill(taken, formatted);
            taken.front() = 's';
          }
          if (copied) {
            rewritten += format.substr(copied);
            format = rewritten;
          }
        }
      }
      output.items.push_back(sim::SimBytesConstantOp::create(
          builder, getSemanticLocation(literal), format));
      output.flags.push_back(isFormat ? TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT
                                      : 0);
      continue;
    }

    // Start a separate group of managed reads for each monitor argument
    // that needs one. A write to one object must not evaluate the arguments
    // that read other objects (21.2.3).
    const bool monitor =
        initialConversions.empty() &&
        sim::has<sim::metadata::Observer>(child) &&
        sim::has<sim::metadata::MonitorCallback>(child->getParentOp());
    bool captured = expressionCaptures.contains(child);
    SmallVector<Operation *> capturedOperands;
    llvm::scope_exit releaseOperands([&] {
      for (Operation *operand : capturedOperands)
        expressionCaptures.erase(operand);
    });
    auto evaluate = [&](Operation *operand, bool keep) -> FailureOr<Value> {
      sim::SimObserverReadsBeginOp begin;
      llvm::SetVector<Value> reads;
      llvm::SaveAndRestore recording(observedDependencies,
                                     monitor ? &reads : observedDependencies);
      if (monitor)
        begin = sim::SimObserverReadsBeginOp::create(
            builder, getSemanticLocation(operand), function.getArgument(0));
      // %v uses the selection twice, for the value and for the net.
      if (!captured &&
          (consumingSpecifier == 'v' || consumingSpecifier == '?') &&
          failed(captureSelectOperands(operand, capturedOperands)))
        return failure();
      FailureOr<Value> value = keep ? lowerKeptValue(operand, monitorIndex)
                                    : lowerExpression(operand);
      if (!monitor || failed(value))
        return value;
      ++monitorIndex;
      bool managed = callsReportingSubroutine(operand);
      for (Value read : reads)
        if (read.getDefiningOp<sim::SimManagedWatchOp>()) {
          OpBuilder::InsertionGuard guard(builder);
          builder.setInsertionPointAfterValue(read);
          sim::SimObserverManagedReadOp::create(builder, read.getLoc(),
                                                function.getArgument(0), read);
          managed = true;
        }
      if (managed)
        output.managedArguments.insert(operand);
      else
        begin.erase();
      return value;
    };
    if (monitor && showsStrength(child))
      for (Operation *selector : getObserverReads(child).indices) {
        auto selected = evaluate(selector, true);
        if (failed(selected))
          return failure();
        expressionCaptures[selector] = *selected;
        capturedOperands.push_back(selector);
      }
    auto value =
        evaluate(child, monitor && !captured &&
                            sim::has<sim::metadata::ObserverKeepsValue>(child));
    if (failed(value))
      return failure();
    output.sourceValues[index] = *value;
    if (isFormat) {
      Value format = *value;
      if (!isa<sim::StringType>(format.getType())) {
        FailureOr<Value> bytes =
            lowerByteArrayString(format, getSemanticLocation(child));
        if (succeeded(bytes))
          format = *bytes;
        else {
          FailureOr<Value> packed =
              toPackedScalar(format, getSemanticLocation(child));
          if (failed(packed)) {
            emitError(getSemanticLocation(child))
                << "format string must have integral, unpacked byte array, "
                   "or string type";
            return failure();
          }
          format = sim::SimStringFromPackedOp::create(
              builder, getSemanticLocation(child), stringType, *packed);
        }
      }
      // IEEE 1800-2023 21.3.3: any expression can be the format. One with a
      // constant value says, as a literal does, which conversion prints each
      // argument.
      if (std::optional<std::string> text = getConstantText(format)) {
        output.items.push_back(sim::SimBytesConstantOp::create(
            builder, getSemanticLocation(child), builder.getStringAttr(*text)));
        output.flags.push_back(TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT);
        (void)parseOutputConversions(*text, pendingConversions);
        constantFormat = true;
        continue;
      }
      output.items.push_back(format);
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_STRING |
                             TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT);
      dynamicFormatOwnsRemainder = true;
      continue;
    }
    if (constantFormat && consumingSpecifier &&
        !canConvertAggregate((*value).getType(), consumingSpecifier)) {
      emitError(getSemanticLocation(child))
          << "argument type does not match format specifier '%"
          << StringRef(&consumingSpecifier, 1) << "'";
      return failure();
    }
    auto semanticTypeAttr = child->getAttrOfType<TypeAttr>("semantic_type");
    Type sourceType = semanticTypeAttr ? semanticTypeAttr.getValue() : Type{};
    // With a format that is no literal, a pattern is for %p alone: any other
    // conversion of the operand is the type error that the frontend reports for
    // a literal format (IEEE 1800-2023 21.2.1.1, 21.3.3).
    bool uncheckedConversion =
        consumingSpecifier == '?' ||
        (constantFormat && consumingSpecifier && consumingSpecifier != 'p');
    int32_t patternFlags =
        TALOS_RT_OUTPUT_ITEM_STRING |
        (uncheckedConversion ? TALOS_RT_OUTPUT_ITEM_PATTERN : 0);
    // The net that %v of the operand shows the strength of, or null. A value
    // derived from a net, as by arithmetic, is no net (21.2.1.4).
    auto findNet = [&](Value scalar) -> FailureOr<Value> {
      if (auto read = (*value).getDefiningOp<sim::SimNetReadOp>())
        return read.getNet();
      if (!captured && (consumingSpecifier == 'v' || consumingSpecifier == '?'))
        return lowerStrengthNet(child, scalar);
      return Value{};
    };
    // Adds a packed value with the text that %p prints for it. As an extension,
    // %v of a run-time format shows the strength of the net of a structure or
    // enum of one bit.
    auto appendNamedValue = [&](Value scalar, Value name) -> LogicalResult {
      int32_t flags = TALOS_RT_OUTPUT_ITEM_ENUM |
                      (isSignedNode(child) ? TALOS_RT_OUTPUT_ITEM_SIGNED : 0);
      output.items.append({scalar, name});
      if (consumingSpecifier == '?' &&
          sim::getPackedWidth(scalar.getType()) == 1u) {
        FailureOr<Value> net = findNet(scalar);
        if (failed(net))
          return failure();
        if (*net) {
          output.items.push_back(*net);
          flags |= TALOS_RT_OUTPUT_ITEM_NET;
        }
      }
      output.flags.push_back(flags);
      return success();
    };
    ArrayAttr enumFormats = sim::get<sim::metadata::EnumFormats>(child);
    if (uncheckedConversion &&
        isa<sim::UnpackedArrayType, sim::DynamicArrayType, sim::QueueType>(
            (*value).getType()) &&
        canConvertAggregate((*value).getType(), 's')) {
      // The runtime prints a container of characters as text or, with %p, as a
      // pattern. As an extension, a character is any value of 8 bits, and not
      // only a byte. %p prints the names of enum elements, which the item
      // carries beside the container.
      Location itemLocation = getSemanticLocation(child);
      FailureOr<Value> characters = *value;
      if (isa<sim::UnpackedArrayType>((*value).getType()))
        characters = copyToDynamicArray(*value, itemLocation);
      if (failed(characters))
        return failure();
      int32_t flags = getContainerItemFlags(sourceType);
      output.items.push_back(*characters);
      if (consumingSpecifier == '?' && needsSourcePattern(sourceType)) {
        FailureOr<Value> pattern = formatAssignmentPattern(
            *value, sourceType, enumFormats, itemLocation);
        if (failed(pattern))
          return failure();
        output.items.push_back(*pattern);
        flags |= TALOS_RT_OUTPUT_ITEM_ENUM;
      }
      output.flags.push_back(flags);
      continue;
    }
    if (consumingSpecifier == 'p' || consumingSpecifier == '?') {
      // IEEE 1800-2023 21.2.1.6 formats a singular %p operand as an element
      // of an assignment pattern: a packed structure prints as a named
      // pattern, a string or string literal in quotes and a null chandle or
      // event as null. These, and containers whose elements need source names,
      // are rendered here; other operands keep their runtime rendering.
      Value rendered = *value;
      auto sourceAggregate =
          dyn_cast_or_null<semantic::SourceAggregateType>(sourceType);
      bool packedStructure = sourceAggregate && sourceAggregate.getIsPacked() &&
                             !sourceAggregate.getIsUnion();
      bool render =
          packedStructure ||
          isa<sim::StringType, sim::ChandleType, sim::EventType,
              sim::CovergroupHandleType, sim::MailboxType, sim::SemaphoreType>(
              rendered.getType()) ||
          (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
               rendered.getType()) &&
           (needsSourcePattern(sourceType) ||
            holdsIdentityHandles(rendered.getType())));
      if (consumingSpecifier == '?' &&
          isa<sim::StringType>(rendered.getType())) {
        // The runtime prints the string itself, or the literal for %p.
        output.items.push_back(rendered);
        output.flags.push_back(TALOS_RT_OUTPUT_ITEM_STRING |
                               TALOS_RT_OUTPUT_ITEM_STRING_LITERAL);
        continue;
      }
      if (getOutputLiteral(child)) {
        FailureOr<Value> packed =
            toPackedScalar(rendered, getSemanticLocation(child));
        if (failed(packed))
          return failure();
        rendered = sim::SimStringFromPackedOp::create(
            builder, getSemanticLocation(child), stringType, *packed);
        render = true;
      }
      if (render) {
        // With a format that only the run shows, the item carries its packed
        // value for the other conversions.
        FailureOr<Value> scalar = Value{};
        if (consumingSpecifier == '?' &&
            sim::getPackedScalarType((*value).getType())) {
          scalar = toPackedScalar(*value, getSemanticLocation(child));
          if (failed(scalar))
            return failure();
        }
        FailureOr<Value> pattern = formatAssignmentPattern(
            rendered, sourceType, enumFormats, getSemanticLocation(child));
        if (failed(pattern))
          return failure();
        if (*scalar) {
          if (failed(appendNamedValue(*scalar, *pattern)))
            return failure();
          continue;
        }
        output.items.push_back(*pattern);
        output.flags.push_back(patternFlags);
        continue;
      }
    }
    if (isa<FloatType>((*value).getType())) {
      FailureOr<Value> real = convert(*value, builder.getF64Type(), false,
                                      getSemanticLocation(child));
      if (failed(real))
        return failure();
      output.items.push_back(*real);
      Operation *spelling = child;
      while (isa<semantic::SVConversionExpressionOp>(spelling)) {
        SmallVector<Operation *> converted = getChildren(spelling);
        if (converted.size() != 1)
          break;
        spelling = converted.front();
      }
      auto system = dyn_cast<semantic::SVCallExpressionOp>(spelling);
      bool isRealtime = system && system.getIsSystemCall() &&
                        system.getCalleeName() == "$realtime";
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_REAL |
                             (isRealtime ? TALOS_RT_OUTPUT_ITEM_REAL_TIME : 0));
    } else if (isa<sim::StringType>((*value).getType())) {
      // A %s operand folded from a string parameter has the same bytes as
      // a source literal. A clocked assertion that only prints the name
      // then needs no managed string in its suspension frame.
      if (auto literal = value->getDefiningOp<sim::SimStringLiteralOp>();
          literal && interpretLiteralsAsFormats && consumingSpecifier == 's') {
        output.items.push_back(sim::SimBytesConstantOp::create(
            builder, literal.getLoc(), literal.getValueAttr()));
        output.flags.push_back(0);
        continue;
      }
      // IEEE 1800-2023 21.2.1: % specifies a format in a string literal
      // argument only. The value of a string expression is printed as it is.
      output.items.push_back(*value);
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_STRING);
    } else if (isa<sim::UnpackedArrayType>((*value).getType()) &&
               isByteArrayType((*value).getType()) &&
               consumingSpecifier != 'p' && !uncheckedConversion) {
      // An unpacked array of bytes prints as the string of its bytes, except
      // with %p: an unpacked array prints as an assignment pattern of its
      // elements (IEEE 1800-2023 21.2.1.6).
      FailureOr<Value> bytes =
          lowerByteArrayString(*value, getSemanticLocation(child));
      if (failed(bytes))
        return failure();
      output.items.push_back(*bytes);
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_STRING);
    } else if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
                   (*value).getType())) {
      // An empty container has no element whose type the runtime could check.
      output.items.push_back(*value);
      output.flags.push_back(
          getContainerItemFlags(sourceType) |
          (consumingSpecifier != 'p' &&
                   !canConvertAggregate((*value).getType(), 's')
               ? TALOS_RT_OUTPUT_ITEM_PATTERN
               : 0));
    } else if (isa<sim::ClassHandleType>((*value).getType())) {
      // IEEE 1800-2017 21.2.1.7 gives class handles singular assignment-
      // pattern formatting: null is spelled "null" and non-null rendering is
      // implementation dependent. Preserve the typed handle for the runtime
      // instead of pretending it is a packed integer.
      output.items.push_back(*value);
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_CLASS);
    } else if (isa<sim::ProcessType>((*value).getType())) {
      // IEEE 1800-2017 21.2.1.7 gives a process handle the same singular
      // treatment as any other handle: null spells "null" and a live handle
      // renders implementation dependently.
      output.items.push_back(*value);
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_PROCESS);
    } else if (isa<sim::VirtualInterfaceType>((*value).getType())) {
      // Preserve the typed handle through formatted output. Its runtime
      // representation is a stable elaborated scope identity, but treating
      // that identity as a packed vector would give the handle integer
      // assignment-pattern semantics rather than handle semantics for %p.
      output.items.push_back(*value);
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_VIRTUAL_INTERFACE);
    } else if (auto unionType =
                   dyn_cast<sim::UnpackedUnionType>((*value).getType());
               unionType && unionType.getIsTagged()) {
      auto semanticType = child->getAttrOfType<TypeAttr>("semantic_type");
      if (!semanticType) {
        emitError(getSemanticLocation(child))
            << "tagged-union output operand has no semantic type";
        return failure();
      }
      FailureOr<Value> pattern =
          formatTaggedUnionPattern(*value, semanticType.getValue(), enumFormats,
                                   getSemanticLocation(child));
      if (failed(pattern))
        return failure();
      output.items.push_back(*pattern);
      output.flags.push_back(patternFlags);
    } else if ((consumingSpecifier == 'u' || consumingSpecifier == 'z' ||
                consumingSpecifier == '?') &&
               isa<sim::UnpackedStructType, sim::UnpackedUnionType>(
                   (*value).getType())) {
      char rawMode = consumingSpecifier == '?' ? '?' : consumingSpecifier;
      FailureOr<std::pair<Value, Value>> raw = formatUnpackedAggregateRaw(
          *value, getSemanticLocation(child), rawMode);
      if (failed(raw)) {
        FailureOr<Value> pattern = formatAssignmentPattern(
            *value, sourceType, enumFormats, getSemanticLocation(child));
        if (failed(pattern))
          return failure();
        output.items.push_back(*pattern);
        output.flags.push_back(patternFlags);
        continue;
      }
      Value pattern;
      if (consumingSpecifier == '?') {
        FailureOr<Value> rendered = formatAssignmentPattern(
            *value, sourceType, enumFormats, getSemanticLocation(child));
        if (failed(rendered))
          return failure();
        pattern = *rendered;
      } else {
        pattern = raw->first ? raw->first : raw->second;
      }
      Value twoState = raw->first ? raw->first : pattern;
      Value fourState = raw->second ? raw->second : pattern;
      output.items.append({pattern, twoState, fourState});
      output.flags.push_back(TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE);
    } else if (isUnpackedAggregateType((*value).getType())) {
      // An unpacked aggregate has no packed value to hand the runtime; its
      // only formatted rendering is the IEEE 1800-2023 21.2.1.6 assignment
      // pattern, which the compiler can build because the shape is static.
      FailureOr<Value> pattern = formatAssignmentPattern(
          *value, sourceType, enumFormats, getSemanticLocation(child));
      if (failed(pattern))
        return failure();
      output.items.push_back(*pattern);
      output.flags.push_back(patternFlags);
    } else if (auto enumValues =
                   sim::get<sim::metadata::EnumFormatValues>(child);
               enumValues &&
               (consumingSpecifier == 'p' || consumingSpecifier == '?')) {
      auto enumNames = sim::get<sim::metadata::EnumFormatNames>(child);
      FailureOr<Value> scalar =
          toPackedScalar(*value, getSemanticLocation(child));
      FailureOr<Value> name =
          succeeded(scalar)
              ? lowerEnumFormatName(*scalar, enumValues, enumNames,
                                    getSemanticLocation(child))
              : FailureOr<Value>(failure());
      if (failed(scalar) || failed(name)) {
        emitError(getSemanticLocation(child))
            << "formatted enum has malformed frozen inventory";
        return failure();
      }
      if (failed(appendNamedValue(*scalar, *name)))
        return failure();
    } else {
      auto semanticType = child->getAttrOfType<TypeAttr>("semantic_type");
      if (semanticType && isa<semantic::EnumType>(semanticType.getValue()) &&
          (consumingSpecifier == 'p' || consumingSpecifier == '?')) {
        emitError(getSemanticLocation(child))
            << "enum assignment-pattern format has no declaration inventory";
        return failure();
      }
      FailureOr<Value> scalar =
          toPackedScalar(*value, getSemanticLocation(child));
      if (failed(scalar))
        return failure();
      output.items.push_back(*scalar);
      int32_t flags = isSignedNode(child) ? TALOS_RT_OUTPUT_ITEM_SIGNED : 0;
      FailureOr<Value> net = findNet(*scalar);
      if (failed(net))
        return failure();
      if (*net) {
        output.items.push_back(*net);
        flags |= TALOS_RT_OUTPUT_ITEM_NET;
      }
      output.flags.push_back(flags);
    }
  }
  return output;
}

FailureOr<Value>
UnitLowering::lowerStringFormatSystemCall(semantic::SVCallExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  StringRef name = op.getCalleeName();
  bool task = op.getSubroutineKind() == semantic::SVSubroutineKind::Task;
  size_t formatIndex = task ? 1 : 0;
  if (children.size() <= formatIndex) {
    emitError(location) << name << " requires "
                        << (task ? "a destination and a format string"
                                 : "a format string");
    return failure();
  }

  FailureOr<LoweredOutputList> output = lowerOutputListItems(
      ArrayRef(children).drop_front(formatIndex), false, 0);
  if (failed(output))
    return failure();
  auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);
  if (!timeMultiplier) {
    function.emitError("code unit has no frozen time scale");
    return failure();
  }
  StringAttr lexicalScope = getSystemScopeDisplayPath(op);
  if (!lexicalScope)
    lexicalScope = getUnitDisplayScope();
  if (!lexicalScope) {
    op.emitError("string formatting call has no elaborated lexical scope");
    return failure();
  }
  IntegerAttr timePrecision = designTimePrecisionExponent();
  Type stringType = sim::StringType::get(function.getContext());
  Value result = sim::SimStringOutputFormatOp::create(
      builder, location, stringType, function.getBody().front().getArgument(0),
      output->items, sim::Radix::Decimal, output->flags, lexicalScope,
      op.getSystemLibraryCellAttr(), timeMultiplier, timePrecision);
  if (!task)
    return result;

  Operation *destinationNode = children.front();
  if (auto assignment =
          dyn_cast<semantic::SVAssignmentExpressionOp>(destinationNode)) {
    SmallVector<Operation *> assignmentChildren = getChildren(assignment);
    if (assignmentChildren.empty())
      return failure();
    destinationNode = assignmentChildren.front();
  }
  FailureOr<Value> destination = lowerWriteTarget(destinationNode);
  if (failed(destination)) {
    emitError(getSemanticLocation(destinationNode))
        << "$sformat destination must be a writable variable";
    return failure();
  }
  Type destinationType = getReferenceElementType(*destination);
  bool integral =
      isa<IntegerType, sim::LogicType, sim::PackedArrayType,
          sim::PackedStructType, sim::PackedUnionType>(destinationType);
  bool byteArray = isByteContainerType(destinationType);
  if (auto array = dyn_cast<sim::UnpackedArrayType>(destinationType))
    if (auto element = dyn_cast<IntegerType>(array.getElementType()))
      byteArray = element.getWidth() == 8;
  if (!isa<sim::StringType>(destinationType) && !integral && !byteArray) {
    emitError(getSemanticLocation(destinationNode))
        << "$sformat destination must have integral, unpacked byte array, or "
           "string type";
    return failure();
  }
  FailureOr<Value> converted =
      lowerFormattedResult(result, destinationType, location);
  if (failed(converted) ||
      failed(storeReference(*destination, *converted, location)))
    return failure();
  return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                   builder.getBoolAttr(false))
      .getResult();
}

bool UnitLowering::isByteContainerType(Type type) {
  Type element;
  if (auto array = dyn_cast<sim::DynamicArrayType>(type))
    element = array.getElementType();
  else if (auto queue = dyn_cast<sim::QueueType>(type))
    element = queue.getElementType();
  auto integer = dyn_cast_or_null<IntegerType>(element);
  return integer && integer.getWidth() == 8;
}

bool UnitLowering::isByteArrayType(Type type) {
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
    auto integer = dyn_cast<IntegerType>(array.getElementType());
    return integer && integer.getWidth() == 8;
  }
  return isByteContainerType(type);
}

FailureOr<Value> UnitLowering::lowerByteArrayString(Value value,
                                                    Location location,
                                                    bool preserveNulls) {
  Type stringType = sim::StringType::get(function.getContext());
  if (isByteContainerType(value.getType())) {
    if (preserveNulls)
      return sim::SimStringScanSourceOp::create(builder, location, stringType,
                                               value)
          .getResult();
    return lowerByteContainerString(value, location);
  }
  if (!isByteArrayType(value.getType()))
    return failure();
  auto array = cast<sim::UnpackedArrayType>(value.getType());
  SmallVector<Value> characters;
  unsigned count = sim::getAggregateNumElements(array);
  Type logicType = sim::LogicType::get(function.getContext(), 8);
  characters.reserve(count);
  for (unsigned index = 0; index != count; ++index) {
    Value character = sim::SimAggregateExtractOp::create(
        builder, location, array.getElementType(), value, index);
    FailureOr<Value> converted = convert(character, logicType, false, location);
    if (failed(converted))
      return failure();
    characters.push_back(*converted);
  }
  Value packed = sim::SimLogicConcatOp::create(
      builder, location, sim::LogicType::get(function.getContext(), count * 8),
      characters);
  // IEEE 1800-2023 21.2.1.7 and 21.3.3 define unpacked byte-array text in
  // left-bound-to-right-bound order. Aggregate operands use that logical
  // order, and the string builders read the most-significant byte first.
  if (preserveNulls)
    return sim::SimStringScanSourceOp::create(builder, location, stringType,
                                             packed)
        .getResult();
  return sim::SimStringFromPackedOp::create(builder, location, stringType,
                                            packed)
      .getResult();
}

FailureOr<Value> UnitLowering::copyToDynamicArray(Value array,
                                                  Location location) {
  Type element = cast<sim::UnpackedArrayType>(array.getType()).getElementType();
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(element, location);
  if (failed(descriptor))
    return failure();
  unsigned count = sim::getAggregateNumElements(array.getType());
  Value size = arith::ConstantIntOp::create(builder, location, count, 64);
  Value container = sim::SimContainerCreateOp::create(
      builder, location,
      sim::DynamicArrayType::get(function.getContext(), element), size,
      descriptor->typeID, descriptor->kind, descriptor->flags,
      descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
      builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor->traceKinds),
      sim::ContainerKind::DynamicArray, 0);
  for (unsigned ordinal = 0; ordinal != count; ++ordinal) {
    Value index = arith::ConstantIntOp::create(builder, location, ordinal, 64);
    Value value = sim::SimAggregateExtractOp::create(builder, location, element,
                                                     array, ordinal);
    sim::SimContainerWriteOp::create(builder, location, container, index,
                                     value);
  }
  return container;
}

FailureOr<Value> UnitLowering::lowerByteContainerString(Value container,
                                                        Location location) {
  // The runtime formats a byte container under %s as its text in one pass.
  Value format = sim::SimBytesConstantOp::create(builder, location, "%s");
  return sim::SimStringOutputFormatOp::create(
             builder, location, sim::StringType::get(function.getContext()),
             function.getBody().front().getArgument(0),
             ValueRange{format, container}, sim::Radix::Decimal,
             ArrayRef<int32_t>{TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT,
                               TALOS_RT_OUTPUT_ITEM_CONTAINER},
             StringAttr{}, StringAttr{}, IntegerAttr{}, IntegerAttr{})
      .getResult();
}

FailureOr<Value> UnitLowering::lowerFormattedResult(Value text,
                                                    Type destinationType,
                                                    Location location) {
  Type i64 = builder.getI64Type();
  if (auto array = dyn_cast<sim::UnpackedArrayType>(destinationType)) {
    // IEEE 1800-2023 5.9 and 21.3.3: string assignment to an unpacked byte
    // array is left-justified, in left-bound-to-right-bound order. getc
    // returns zero beyond the string, providing the required fill.
    SmallVector<Value> bytes;
    unsigned count = sim::getAggregateNumElements(destinationType);
    bytes.reserve(count);
    for (unsigned index = 0; index != count; ++index) {
      Value position = arith::ConstantOp::create(
          builder, location, i64, builder.getI64IntegerAttr(index));
      bytes.push_back(sim::SimStringGetcOp::create(
          builder, location, array.getElementType(), text, position));
    }
    return sim::SimAggregateConstructOp::create(builder, location,
                                                destinationType, bytes)
        .getResult();
  }
  if (!isByteContainerType(destinationType))
    return convert(text, destinationType, false, location);

  // A dynamic array or queue takes the size of the text, except that a
  // bounded queue keeps only its first bound + 1 characters and warns when it
  // discards the rest (7.10.5, lrm-2023.txt:10789-10791).
  auto queue = dyn_cast<sim::QueueType>(destinationType);
  Type element =
      queue ? queue.getElementType()
            : cast<sim::DynamicArrayType>(destinationType).getElementType();
  FailureOr<ContainerElementDescriptor> descriptor =
      describeContainerElement(element, location);
  if (failed(descriptor))
    return failure();
  Value zero = arith::ConstantOp::create(builder, location, i64,
                                         builder.getI64IntegerAttr(0));
  Value size = sim::SimStringLengthOp::create(builder, location, i64, text);
  if (queue && queue.getBound()) {
    Value capacity = arith::ConstantOp::create(
        builder, location, i64,
        builder.getI64IntegerAttr(queue.getBound() + 1));
    Value excess = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ugt, size, capacity);
    Block *warn = addBlock();
    Block *kept = addBlock();
    cf::CondBranchOp::create(builder, location, excess, warn, ValueRange{},
                             kept, ValueRange{});
    setCurrent(warn);
    emitRuntimeWarning(location, "bounded queue assignment discarded elements");
    cf::BranchOp::create(builder, location, kept);
    setCurrent(kept);
    size = arith::MinUIOp::create(builder, location, size, capacity);
  }
  // A queue starts empty and grows by insertion.
  Value container = sim::SimContainerCreateOp::create(
      builder, location, destinationType, queue ? zero : size,
      descriptor->typeID, descriptor->kind, descriptor->flags,
      descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
      builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor->traceKinds),
      queue ? sim::ContainerKind::Queue : sim::ContainerKind::DynamicArray,
      queue ? (queue.getBound() ? queue.getBound() : UINT64_MAX) : 0);
  Block *header = addBlock();
  header->addArgument(i64, location);
  Block *body = addBlock();
  Block *exit = addBlock();
  cf::BranchOp::create(builder, location, header, ValueRange{zero});
  setCurrent(header);
  Value index = header->getArgument(0);
  Value more = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, index, size);
  cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                           ValueRange{});
  setCurrent(body);
  Value character =
      sim::SimStringGetcOp::create(builder, location, element, text, index);
  if (queue)
    sim::SimQueueInsertOp::create(builder, location, container, index,
                                  character);
  else
    sim::SimContainerWriteOp::create(builder, location, container, index,
                                     character);
  Value one = arith::ConstantOp::create(builder, location, i64,
                                        builder.getI64IntegerAttr(1));
  Value next = arith::AddIOp::create(builder, location, index, one);
  cf::BranchOp::create(builder, location, header, ValueRange{next});
  setCurrent(exit);
  return container;
}

FailureOr<Value>
UnitLowering::lowerDisplaySystemCall(semantic::SVCallExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  StringRef name = op.getCalleeName();
  Value context = function.getBody().front().getArgument(0);
  auto i32 = builder.getI32Type();

  auto constant = [&](IntegerType type, int64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getIntegerAttr(type, value));
  };
  auto lowerInteger = [&](Operation *child,
                          IntegerType type) -> FailureOr<Value> {
    FailureOr<Value> value = lowerExpression(child);
    if (failed(value))
      return failure();
    return convert(*value, type, isSignedNode(child), location);
  };
  auto dummyTaskResult = [&]() -> Value {
    return constant(builder.getI1Type(), 0);
  };

  if (name == "$monitoron" || name == "$monitoroff") {
    if (!children.empty()) {
      emitError(location) << name << " accepts no arguments";
      return failure();
    }
    sim::SimMonitorControlOp::create(builder, location, name == "$monitoron");
    return dummyTaskResult();
  }

  if (name == "$printtimescale") {
    if (children.size() > 1) {
      emitError(location) << "$printtimescale accepts zero or one scope";
      return failure();
    }
    StringAttr targetPath = op.getSystemScopePathAttr();
    if (!children.empty())
      targetPath =
          children.front()->getAttrOfType<StringAttr>("referenced_path");
    if (!targetPath) {
      emitError(location) << "$printtimescale has no elaborated target scope";
      return failure();
    }

    auto targetScope = snapshot.scopes.find(targetPath);
    IntegerAttr unit;
    IntegerAttr precision;
    if (targetScope != snapshot.scopes.end()) {
      unit = targetScope->second.unit;
      precision = targetScope->second.precision;
    } else if (!children.empty()) {
      // The frontend froze the time scale of a $unit target.
      unit = op->getAttrOfType<IntegerAttr>("target_time_unit_fs");
      precision = op->getAttrOfType<IntegerAttr>("target_time_precision_fs");
    } else {
      unit = op->getAttrOfType<IntegerAttr>("system_scope_time_unit_fs");
      precision =
          op->getAttrOfType<IntegerAttr>("system_scope_time_precision_fs");
      if (auto path = op->getAttrOfType<StringAttr>("system_time_scope_path"))
        targetPath = path;
    }
    if (!unit || !precision) {
      emitError(location) << "$printtimescale target scope '"
                          << targetPath.getValue()
                          << "' has no simulation descriptor";
      return failure();
    }

    auto formatScale = [](uint64_t femtoseconds) -> std::string {
      static constexpr std::pair<uint64_t, StringLiteral> scales[] = {
          {1'000'000'000'000'000ULL, "s"},
          {1'000'000'000'000ULL, "ms"},
          {1'000'000'000ULL, "us"},
          {1'000'000ULL, "ns"},
          {1'000ULL, "ps"},
          {1ULL, "fs"},
      };
      for (auto [factor, suffix] : scales)
        if (femtoseconds >= factor && femtoseconds % factor == 0)
          return (Twine(femtoseconds / factor) + suffix).str();
      return (Twine(femtoseconds) + "fs").str();
    };
    // IEEE 1800-2023 20.4.2 names a $root target "$root", not by the
    // escaped hierarchical name of the root scope.
    StringRef targetName =
        targetScope != snapshot.scopes.end() && targetScope->second.root
            ? StringRef("$root")
            : targetPath.getValue();
    std::string text = (Twine("Time scale of (") + targetName + ") is " +
                        formatScale(unit.getValue().getZExtValue()) + " / " +
                        formatScale(precision.getValue().getZExtValue()))
                           .str();
    Value item =
        sim::SimBytesConstantOp::create(builder, location, text).getResult();
    Value descriptor = constant(i32, 1);
    sim::SimDisplayOp::create(builder, location, context, descriptor, item,
                              true, sim::Radix::Decimal, ArrayRef<int32_t>{0},
                              targetPath, StringAttr{},
                              builder.getI64IntegerAttr(1), IntegerAttr{});
    return dummyTaskResult();
  }

  StringRef postponedDisplay;
  bool persistentMonitor = false;
  if (name == "$strobe")
    postponedDisplay = "$display";
  else if (name == "$strobeb")
    postponedDisplay = "$displayb";
  else if (name == "$strobeo")
    postponedDisplay = "$displayo";
  else if (name == "$strobeh")
    postponedDisplay = "$displayh";
  else if (name == "$fstrobe")
    postponedDisplay = "$fdisplay";
  else if (name == "$fstrobeb")
    postponedDisplay = "$fdisplayb";
  else if (name == "$fstrobeo")
    postponedDisplay = "$fdisplayo";
  else if (name == "$fstrobeh")
    postponedDisplay = "$fdisplayh";
  else if (name == "$monitor") {
    postponedDisplay = "$display";
    persistentMonitor = true;
  } else if (name == "$monitorb") {
    postponedDisplay = "$displayb";
    persistentMonitor = true;
  } else if (name == "$monitoro") {
    postponedDisplay = "$displayo";
    persistentMonitor = true;
  } else if (name == "$monitorh") {
    postponedDisplay = "$displayh";
    persistentMonitor = true;
  } else if (name == "$fmonitor") {
    postponedDisplay = "$fdisplay";
    persistentMonitor = true;
  } else if (name == "$fmonitorb") {
    postponedDisplay = "$fdisplayb";
    persistentMonitor = true;
  } else if (name == "$fmonitoro") {
    postponedDisplay = "$fdisplayo";
    persistentMonitor = true;
  } else if (name == "$fmonitorh") {
    postponedDisplay = "$fdisplayh";
    persistentMonitor = true;
  }
  if (!postponedDisplay.empty()) {
    // IEEE 1800-2023 21.3.1: an $fclose cancels the $fstrobe and $fmonitor
    // tasks writing to the closed file, and a later $fopen may reuse its
    // channel. The task therefore names the files its descriptor names at the
    // call, whatever the descriptor's variable or channels become later.
    Value descriptor, epoch;
    if (name.starts_with("$f")) {
      if (children.empty()) {
        emitError(location) << name << " requires a descriptor";
        return failure();
      }
      FailureOr<Value> lowered = lowerInteger(children.front(), i32);
      if (failed(lowered))
        return failure();
      descriptor = *lowered;
      epoch = sim::SimFileEpochOp::create(builder, location,
                                          builder.getI64Type(), context);
    }
    FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> callback =
        outlinePostponedDisplay(op, postponedDisplay, persistentMonitor,
                                descriptor, epoch);
    if (failed(callback))
      return failure();
    sim::SimSpawnOp spawned = sim::SimSpawnOp::create(
        builder, location, callback->first.getSymNameAttr(), callback->second,
        ArrayAttr{}, ArrayAttr{});
    if (persistentMonitor)
      sim::SimMonitorRegisterOp::create(builder, location, spawned.getProcess(),
                                        descriptor, epoch);
    else
      sim::mark<sim::metadata::PostponedDisplay>(spawned);
    return dummyTaskResult();
  }

  struct DisplayKind {
    bool file = false;
    bool newline = false;
    int32_t radix = 10;
    uint32_t descriptor = 1;
    size_t skippedArguments = 0;
    StringRef severity{};
    bool fatal = false;
    bool stringOutput = false;
  };
  std::optional<DisplayKind> display;
  if (name == "$display")
    display = DisplayKind{false, true, 10};
  else if (name == "$displayb")
    display = DisplayKind{false, true, 2};
  else if (name == "$displayo")
    display = DisplayKind{false, true, 8};
  else if (name == "$displayh")
    display = DisplayKind{false, true, 16};
  else if (name == "$write")
    display = DisplayKind{false, false, 10};
  else if (name == "$writeb")
    display = DisplayKind{false, false, 2};
  else if (name == "$writeo")
    display = DisplayKind{false, false, 8};
  else if (name == "$writeh")
    display = DisplayKind{false, false, 16};
  else if (name == "$fdisplay")
    display = DisplayKind{true, true, 10};
  else if (name == "$fdisplayb")
    display = DisplayKind{true, true, 2};
  else if (name == "$fdisplayo")
    display = DisplayKind{true, true, 8};
  else if (name == "$fdisplayh")
    display = DisplayKind{true, true, 16};
  else if (name == "$fwrite")
    display = DisplayKind{true, false, 10};
  else if (name == "$fwriteb")
    display = DisplayKind{true, false, 2};
  else if (name == "$fwriteo")
    display = DisplayKind{true, false, 8};
  else if (name == "$fwriteh")
    display = DisplayKind{true, false, 16};
  else if (name == "$swrite") {
    display = DisplayKind{false, false, 10};
    display->stringOutput = true;
  } else if (name == "$swriteb") {
    display = DisplayKind{false, false, 2};
    display->stringOutput = true;
  } else if (name == "$swriteo") {
    display = DisplayKind{false, false, 8};
    display->stringOutput = true;
  } else if (name == "$swriteh") {
    display = DisplayKind{false, false, 16};
    display->stringOutput = true;
  } else if (name == "$info")
    display = DisplayKind{false, true, 10, 0x80000002u, 0, "INFO", false};
  else if (name == "$warning")
    display = DisplayKind{false, true, 10, 0x80000002u, 0, "WARNING", false};
  else if (name == "$error")
    display = DisplayKind{false, true, 10, 0x80000002u, 0, "ERROR", false};
  else if (name == "$fatal")
    display =
        DisplayKind{false,   true, 10, 0x80000002u, children.empty() ? 0u : 1u,
                    "FATAL", true};
  if (display) {
    size_t firstItem =
        display->file || display->stringOutput ? 1 : display->skippedArguments;
    if (children.size() < firstItem) {
      emitError(location) << name << " has too few arguments";
      return failure();
    }
    Value verbosity;
    if (display->fatal) {
      verbosity = constant(i32, 1);
      if (!children.empty()) {
        FailureOr<Value> lowered = lowerInteger(children.front(), i32);
        if (failed(lowered))
          return failure();
        verbosity = *lowered;
      }
    }
    Value descriptor = constant(i32, static_cast<int32_t>(display->descriptor));
    if (display->file) {
      if (children.empty()) {
        emitError(location) << name << " requires a descriptor";
        return failure();
      }
      FailureOr<Value> lowered = lowerInteger(children.front(), i32);
      if (failed(lowered))
        return failure();
      descriptor = *lowered;
      if (Value epoch = values.lookup(fileEpochPath))
        descriptor = sim::SimFileBoundChannelsOp::create(
            builder, location, i32, context, descriptor, epoch);
    }
    SmallVector<Value> items;
    SmallVector<int32_t> flags;
    StringAttr lexicalScope = getSystemScopeDisplayPath(op);
    if (!lexicalScope)
      lexicalScope = getUnitDisplayScope();
    if (!lexicalScope) {
      op.emitError("display call has no elaborated lexical scope");
      return failure();
    }
    if (!display->severity.empty()) {
      std::string file = "<unknown>";
      unsigned line = 0;
      if (auto source = location->findInstanceOf<FileLineColLoc>()) {
        file = source.getFilename().str();
        line = source.getLine();
      }
      std::string prefix =
          (Twine(display->severity) + ": " + file + ":" + Twine(line) + ": ")
              .str();
      prefix += lexicalScope.getValue().str();
      std::string escaped;
      escaped.reserve(prefix.size() + 40);
      appendFormatText(escaped, prefix);
      escaped += ": simulation time %0t: ";
      if (children.size() == firstItem)
        escaped += name.str() + " called.";
      items.push_back(
          sim::SimBytesConstantOp::create(builder, location, escaped)
              .getResult());
      flags.push_back(0);
      FailureOr<Value> time = currentTimeInUnits(location);
      if (failed(time))
        return failure();
      items.push_back(*time);
      flags.push_back(0);
    }
    // IEEE 1800-2023 21.2.3: a monitor also waits on the containers and
    // properties that its arguments, or functions they call, read. Which
    // objects those are is known when it evaluates them.
    const bool monitor = sim::has<sim::metadata::MonitorCallback>(op);
    FailureOr<LoweredOutputList> output =
        lowerOutputListItems(ArrayRef(children).drop_front(firstItem), true);
    if (failed(output))
      return failure();
    if (monitor) {
      ArrayRef<Operation *> monitored =
          ArrayRef(children).drop_front(firstItem);
      for (auto [index, child] : llvm::enumerate(monitored)) {
        if (!sim::has<sim::metadata::Observer>(child))
          continue;
        Value initial = output->sourceValues[index];
        if (!initial) {
          emitError(getSemanticLocation(child))
              << "$monitor doesn't support this argument";
          return failure();
        }
        auto dependencies = [&](Operation *operand) {
          SmallVector<Value> managed;
          if (output->managedArguments.contains(operand))
            managed.push_back(
                sim::SimManagedWatchNullOp::create(builder, location));
          return managed;
        };
        if (showsStrength(child))
          for (Operation *selector : getObserverReads(child).indices) {
            llvm::StringMap<Value> kept;
            addKeptValue(selector, kept);
            auto observer =
                bindObserver(selector, dependencies(selector),
                             /*includeStaticDependencies=*/true, &kept);
            if (failed(observer))
              return failure();
            Value same = arith::ConstantIntOp::create(builder, location, 0, 1);
            monitorObservations.push_back({*observer, same});
          }
        auto managedDependencies = dependencies(child);
        // A value that is no scalar is compared with a copy of the
        // displayed one.
        if (observesDifference(child)) {
          FailureOr<Value> observer = bindDifferenceObserver(
              child, initial, managedDependencies, location);
          if (failed(observer))
            return failure();
          Value same =
              arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(false));
          monitorObservations.push_back({*observer, same});
          continue;
        }
        llvm::StringMap<Value> kept;
        addKeptValue(child, kept);
        FailureOr<Value> observer =
            bindObserver(child, managedDependencies,
                         /*includeStaticDependencies=*/true, &kept);
        if (failed(observer))
          return failure();
        Type resultType =
            cast<sim::ObserverType>((*observer).getType()).getResultType();
        if (isa<sim::ClassHandleType>(initial.getType())) {
          // Keep the handle for %p. The observer compares its identity
          // (IEEE 1800-2023 8.12, 21.2.1.6).
          initial = sim::SimClassIdOp::create(
              builder, getSemanticLocation(child), resultType, initial);
        } else if (!isa<FloatType>(resultType)) {
          const bool bits =
              getComparedBitsType(initial.getType()) == resultType;
          // Nothing writes a variable in the Postponed region (4.4.2.9). A
          // second read keeps a wide value out of the code that formats each
          // member.
          if (bits && !keepsMonitorValue(child)) {
            FailureOr<Value> read = lowerExpression(child);
            if (failed(read))
              return failure();
            initial = *read;
          }
          FailureOr<Value> scalar =
              bits ? lowerComparedBits(initial, resultType, location)
                   : toPackedScalar(initial, getSemanticLocation(child));
          if (failed(scalar))
            return failure();
          initial = *scalar;
        }
        if (initial.getType() != resultType) {
          FailureOr<Value> converted =
              convert(initial, resultType, isSignedNode(child),
                      getSemanticLocation(child));
          if (failed(converted))
            return failure();
          initial = *converted;
        }
        monitorObservations.push_back({*observer, initial});
      }
    }
    llvm::append_range(items, output->items);
    llvm::append_range(flags, output->flags);
    auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);
    if (!timeMultiplier) {
      function.emitError("code unit has no frozen time scale");
      return failure();
    }
    // %t rescales against the design's precision when $timeformat has changed
    // the display units, so the site carries that precision as a decimal
    // exponent in seconds.
    IntegerAttr timePrecision;
    if (auto design = designOp) {
      if (IntegerAttr precisionFs = design.getTimePrecisionFsAttr()) {
        int32_t exponent = -15;
        for (uint64_t scale = precisionFs.getValue().getZExtValue(); scale > 1;
             scale /= 10)
          ++exponent;
        timePrecision = builder.getI32IntegerAttr(exponent);
      }
    }
    if (display->stringOutput) {
      Operation *destinationNode = children.front();
      if (auto assignment =
              dyn_cast<semantic::SVAssignmentExpressionOp>(destinationNode)) {
        SmallVector<Operation *> assignmentChildren = getChildren(assignment);
        if (!assignmentChildren.empty())
          destinationNode = assignmentChildren.front();
      }
      FailureOr<Value> destination = lowerWriteTarget(destinationNode);
      if (failed(destination)) {
        emitError(getSemanticLocation(destinationNode))
            << name << " destination must be a writable variable";
        return failure();
      }
      Type destinationType = getReferenceElementType(*destination);
      bool integral =
          isa<IntegerType, sim::LogicType, sim::PackedArrayType,
              sim::PackedStructType, sim::PackedUnionType>(destinationType);
      bool byteArray = isByteContainerType(destinationType);
      if (auto array = dyn_cast<sim::UnpackedArrayType>(destinationType))
        if (auto element = dyn_cast<IntegerType>(array.getElementType()))
          byteArray = element.getWidth() == 8;
      if (!isa<sim::StringType>(destinationType) && !integral && !byteArray) {
        emitError(getSemanticLocation(destinationNode))
            << name
            << " destination must have integral, unpacked byte array, or "
               "string type";
        return failure();
      }
      Value result = sim::SimStringOutputFormatOp::create(
          builder, location, sim::StringType::get(function.getContext()),
          context, items, static_cast<sim::Radix>(display->radix), flags,
          lexicalScope, op.getSystemLibraryCellAttr(), timeMultiplier,
          timePrecision);
      FailureOr<Value> converted =
          lowerFormattedResult(result, destinationType, location);
      if (failed(converted) ||
          failed(storeReference(*destination, *converted, location)))
        return failure();
      return dummyTaskResult();
    }
    if (name == "$error")
      sim::SimErrorOp::create(builder, location, context);
    if (display->fatal)
      sim::SimFatalOp::create(builder, location, context, verbosity);
    sim::SimDisplayOp::create(
        builder, location, context, descriptor, items, display->newline,
        static_cast<sim::Radix>(display->radix), flags, lexicalScope,
        op.getSystemLibraryCellAttr(), timeMultiplier, timePrecision);
    if (display->fatal) {
      if (failed(emitFunctionReturn(location, std::nullopt, false,
                                    /*emitBlockEventEnd=*/false)))
        return failure();
      setCurrent(addBlock());
    }
    return dummyTaskResult();
  }

  op.emitOpError("is not a supported display system call");
  return failure();
}

} // namespace talos::simlowering
