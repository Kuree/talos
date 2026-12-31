//===- SDF.cpp - The $sdf_annotate calls of a design ----------------------===//

#include "SDF.h"

#include "talos/Dialect/SDF/SDFOps.h"
#include "talos/Frontend/SDF.h"
#include "talos/Runtime/SDFSyntax.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Verifier.h"

#include "slang/ast/ASTVisitor.h"
#include "slang/ast/Compilation.h"
#include "slang/ast/EvalContext.h"
#include "slang/ast/expressions/AssignmentExpressions.h"
#include "slang/ast/expressions/CallExpression.h"
#include "slang/ast/expressions/MiscExpressions.h"
#include "slang/ast/expressions/OperatorExpressions.h"
#include "slang/ast/expressions/SelectExpressions.h"
#include "slang/ast/statements/MiscStatements.h"
#include "slang/ast/symbols/BlockSymbols.h"
#include "slang/ast/symbols/InstanceSymbols.h"
#include "slang/ast/symbols/PortSymbols.h"
#include "slang/ast/symbols/SubroutineSymbols.h"
#include "slang/ast/symbols/VariableSymbols.h"
#include "slang/parsing/KnownSystemName.h"
#include "slang/syntax/SyntaxTree.h"
#include "slang/syntax/SyntaxVisitor.h"
#include "slang/text/SourceManager.h"

#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace llvm;

namespace talos::frontend {

/// The binary digits of `value`, the highest first.
static std::string getBits(const slang::SVInt &value) {
  std::string bits;
  for (auto i = static_cast<int32_t>(value.getBitWidth()); i-- != 0;)
    bits.push_back(value[i].toChar());
  return bits;
}

std::string getSDFConditionText(const slang::ast::Symbol &scope,
                                const slang::ast::Expression &expression) {
  const auto &source = expression.unwrapImplicitConversions();
  if (!source.syntax)
    return {};
  // Use the expanded tokens. A macro definition's source range can name its
  // formal parameters instead of the operands of COND (32.4.1).
  llvm::StringMap<std::string> constants;
  slang::ast::EvalContext context(scope);
  source.visitSymbolReferences([&](const slang::ast::Expression &reference,
                                   const slang::ast::Symbol &symbol) {
    using Kind = slang::ast::SymbolKind;
    if (!reference.syntax ||
        (symbol.kind != Kind::Parameter && symbol.kind != Kind::Specparam &&
         symbol.kind != Kind::EnumValue))
      return;
    slang::ConstantValue value = reference.eval(context);
    auto name = sdf::PathCondition::guard(reference.syntax->toString());
    if (value && value.isInteger() && name.size() == 1 &&
        StringRef(name.front()).starts_with("id:"))
      constants[StringRef(name.front()).drop_front(3)] =
          sdf::PathCondition::constant(getBits(value.integer()),
                                       value.integer().isSigned());
  });
  return sdf::PathCondition::sourceText(
      source.syntax->toString(), [&](std::string_view name) {
        return constants.lookup(StringRef(name.data(), name.size()));
      });
}

namespace {

struct DesignInventory
    : slang::ast::ASTVisitor<DesignInventory, slang::ast::VisitFlags::AllGood> {
  struct AnnotationCall {
    const slang::ast::CallExpression *call;
    const slang::ast::InstanceSymbol *owner;
  };

  SmallVector<const slang::ast::InstanceSymbol *> instances;
  DenseMap<const slang::ast::InstanceBodySymbol *,
           const slang::ast::InstanceSymbol *>
      instanceByBody;
  SmallVector<AnnotationCall, 2> calls;
  DenseSet<const slang::ast::CallExpression *> startupCalls;
  SmallVector<const slang::ast::CallExpression *, 2> orderedStartupCalls;
  DenseMap<const slang::ast::CallExpression *,
           const slang::ast::ProceduralBlockSymbol *>
      startupBlock;
  DenseMap<const slang::ast::CallExpression *,
           const slang::ast::InstanceSymbol *>
      callOwner;
  /// Values that an assignment, increment, non-input call argument, system
  /// call argument or port connection may write. Every value an expression
  /// in such a position names is included, so the set over-approximates.
  DenseSet<const slang::ast::Symbol *> writtenValues;
  const slang::ast::InstanceSymbol *currentInstance = nullptr;

  void recordWritten(const slang::ast::Expression &expression) {
    struct Collector
        : slang::ast::ASTVisitor<Collector, slang::ast::VisitFlags::AllGood> {
      DenseSet<const slang::ast::Symbol *> &written;
      explicit Collector(DenseSet<const slang::ast::Symbol *> &written)
          : written(written) {}
      void handle(const slang::ast::NamedValueExpression &value) {
        written.insert(&value.symbol);
      }
      void handle(const slang::ast::HierarchicalValueExpression &value) {
        written.insert(&value.symbol);
      }
    } collector(writtenValues);
    expression.visit(collector);
  }

  void handle(const slang::ast::AssignmentExpression &assignment) {
    recordWritten(assignment.left());
    visitDefault(assignment);
  }

  void handle(const slang::ast::UnaryExpression &unary) {
    using slang::ast::UnaryOperator;
    if (unary.op == UnaryOperator::Preincrement ||
        unary.op == UnaryOperator::Predecrement ||
        unary.op == UnaryOperator::Postincrement ||
        unary.op == UnaryOperator::Postdecrement)
      recordWritten(unary.operand());
    visitDefault(unary);
  }

  const slang::ast::CallExpression *
  sdfCall(const slang::ast::Expression &expr) {
    if (expr.kind != slang::ast::ExpressionKind::Call)
      return nullptr;
    const auto &call = expr.as<slang::ast::CallExpression>();
    return call.isSystemCall() && call.getSubroutineName() == "$sdf_annotate"
               ? &call
               : nullptr;
  }

  bool scanStartupStatement(
      const slang::ast::Statement &statement,
      const slang::ast::ProceduralBlockSymbol &proceduralBlock) {
    using slang::ast::StatementKind;
    switch (statement.kind) {
    case StatementKind::Empty:
    case StatementKind::VariableDeclaration:
      return true;
    case StatementKind::List:
      for (const slang::ast::Statement *child :
           statement.as<slang::ast::StatementList>().list)
        if (!scanStartupStatement(*child, proceduralBlock))
          return false;
      return true;
    case StatementKind::Block: {
      const auto &block = statement.as<slang::ast::BlockStatement>();
      if (block.blockKind != slang::ast::StatementBlockKind::Sequential)
        return false;
      return scanStartupStatement(block.body, proceduralBlock);
    }
    case StatementKind::ExpressionStatement: {
      const auto &expression =
          statement.as<slang::ast::ExpressionStatement>().expr;
      if (const slang::ast::CallExpression *call = sdfCall(expression)) {
        startupCalls.insert(call);
        orderedStartupCalls.push_back(call);
        startupBlock[call] = &proceduralBlock;
        return true;
      }
      if (expression.kind == slang::ast::ExpressionKind::Call) {
        const auto &call = expression.as<slang::ast::CallExpression>();
        if (call.isSystemCall()) {
          StringRef name = call.getSubroutineName();
          // IEEE 1800-2017 21.2.3 makes these calls immediate monitor-state
          // updates. They neither suspend nor terminate the initial process,
          // so a following static annotation still executes once at time
          // zero. Keep the whitelist narrow: an arbitrary system task could
          // terminate the process or otherwise invalidate static ordering.
          if (name == "$monitor" || name == "$monitorb" ||
              name == "$monitoro" || name == "$monitorh" ||
              name == "$monitoron" || name == "$monitoroff")
            return true;
        }
      }
      // A preceding task call can suspend internally. Functions in ordinary
      // value expressions cannot consume simulation time, but a standalone
      // call is conservatively a task boundary in this static tranche.
      return expression.kind != slang::ast::ExpressionKind::Call;
    }
    default:
      // This compile-time tranche must prove source order and time-zero
      // execution. A control-flow, timing, loop, wait, or fork boundary makes
      // both nested calls and later statements conservatively runtime-only.
      return false;
    }
  }

  void handle(const slang::ast::InstanceSymbol &instance) {
    for (const slang::ast::PortConnection *connection :
         instance.getPortConnections())
      if (const slang::ast::Expression *actual = connection->getExpression())
        recordWritten(*actual);
    if (instance.isModule())
      instances.push_back(&instance);
    instanceByBody[&instance.body] = &instance;
    const slang::ast::InstanceSymbol *previous = currentInstance;
    currentInstance = &instance;
    visitDefault(instance);
    currentInstance = previous;
  }

  void handle(const slang::ast::CallExpression &call) {
    bool annotation =
        call.isSystemCall() && call.getSubroutineName() == "$sdf_annotate";
    if (currentInstance && annotation) {
      calls.push_back({&call, currentInstance});
      callOwner[&call] = currentInstance;
    }
    if (call.isSystemCall()) {
      if (!annotation)
        for (const slang::ast::Expression *argument : call.arguments())
          if (argument)
            recordWritten(*argument);
    } else if (const slang::ast::SubroutineSymbol *subroutine =
                   std::get<const slang::ast::SubroutineSymbol *>(
                       call.subroutine)) {
      auto formals = subroutine->getArguments();
      for (auto [index, argument] : llvm::enumerate(call.arguments()))
        if (argument &&
            (index >= formals.size() ||
             formals[index]->direction != slang::ast::ArgumentDirection::In))
          recordWritten(*argument);
    }
    visitDefault(call);
  }

  void handle(const slang::ast::ProceduralBlockSymbol &block) {
    if (currentInstance &&
        block.procedureKind == slang::ast::ProceduralBlockKind::Initial)
      scanStartupStatement(block.getBody(), block);
    visitDefault(block);
  }
};

static const slang::ast::InstanceSymbol *
owningInstance(const slang::ast::Scope &scope,
               const DesignInventory &inventory) {
  const slang::ast::Symbol *symbol = &scope.asSymbol();
  while (symbol) {
    if (symbol->kind == slang::ast::SymbolKind::InstanceBody) {
      auto found = inventory.instanceByBody.find(
          &symbol->as<slang::ast::InstanceBodySymbol>());
      if (found != inventory.instanceByBody.end())
        return found->second;
    }
    const slang::ast::Scope *parent = symbol->getParentScope();
    symbol = parent ? &parent->asSymbol() : nullptr;
  }
  return nullptr;
}

static std::optional<std::string>
constantFilename(const slang::ast::CallExpression &call,
                 const DesignInventory &inventory) {
  if (call.arguments().empty() || !call.arguments().front())
    return std::nullopt;
  slang::ast::EvalContext context(
      std::get<slang::ast::CallExpression::SystemCallInfo>(call.subroutine)
          .scope->asSymbol());
  const slang::ast::Expression *argument = call.arguments().front();
  slang::ConstantValue value = argument->eval(context);
  // IEEE 1800-2023 32.9 accepts any string or integral filename expression.
  // A static variable that nothing writes keeps its constant declaration
  // initializer, which every startup call therefore observes.
  while (!value && argument->kind == slang::ast::ExpressionKind::Conversion)
    argument = &argument->as<slang::ast::ConversionExpression>().operand();
  if (!value && argument->kind == slang::ast::ExpressionKind::NamedValue) {
    const auto &symbol =
        argument->as<slang::ast::NamedValueExpression>().symbol;
    if (symbol.kind == slang::ast::SymbolKind::Variable &&
        symbol.as<slang::ast::VariableSymbol>().lifetime ==
            slang::ast::VariableLifetime::Static &&
        !inventory.writtenValues.contains(&symbol))
      if (const slang::ast::Expression *initializer = symbol.getInitializer()) {
        slang::ast::EvalContext initializerContext(symbol);
        value = initializer->eval(initializerContext);
      }
  }
  if (!value)
    return std::nullopt;
  slang::ConstantValue stringValue = value.convertToStr();
  if (!stringValue || !stringValue.isString())
    return std::nullopt;
  return stringValue.str();
}

struct OptionalStringArgument {
  bool valid = true;
  std::optional<std::string> value;
};

static void callDiagnostic(const slang::SourceManager &sourceManager,
                           const slang::ast::CallExpression &call,
                           StringRef severity, const Twine &message);

static OptionalStringArgument
constantOptionalString(const slang::ast::CallExpression &call, size_t index) {
  if (index >= call.arguments().size() || !call.arguments()[index] ||
      call.arguments()[index]->kind ==
          slang::ast::ExpressionKind::EmptyArgument)
    return {};
  slang::ast::EvalContext context(
      std::get<slang::ast::CallExpression::SystemCallInfo>(call.subroutine)
          .scope->asSymbol());
  slang::ConstantValue value = call.arguments()[index]->eval(context);
  if (!value)
    return {false, std::nullopt};
  slang::ConstantValue stringValue = value.convertToStr();
  if (!stringValue || !stringValue.isString())
    return {false, std::nullopt};
  return {true, stringValue.str()};
}

/// The arguments of `call` after the scope (32.9). False after an error.
static bool readControls(SDFCall &result, const slang::SourceManager &sources,
                         slang::ast::MinTypMax toolCorner) {
  auto fail = [&](const Twine &message) {
    callDiagnostic(sources, *result.call, "error", message);
    return false;
  };
  std::array<std::string, 5> values;
  for (auto [index, value] : llvm::enumerate(values)) {
    OptionalStringArgument argument =
        constantOptionalString(*result.call, 2 + index);
    if (!argument.valid)
      return fail("$sdf_annotate control arguments must be constant strings");
    // Only an omitted mtm_spec has a default.
    if (index == 2 && argument.value && argument.value->empty())
      argument.value = " ";
    value = argument.value.value_or("");
  }
  auto &[config, log, mtm, factors, scale] = values;
  if (!config.empty())
    return fail("$sdf_annotate does not support a config_file");
  if (!factors.empty()) {
    // Table 32-5: a factor for each corner.
    SmallVector<StringRef, 3> parts;
    StringRef(factors).split(parts, ':');
    if (parts.size() != result.factors.size() ||
        llvm::any_of(parts, [](StringRef part) {
          return !sdf::parseDecimal(std::string_view(part));
        }))
      return fail("invalid $sdf_annotate scale_factors; expected three "
                  "decimals separated by colons");
    // Each delay keeps its sign.
    for (auto [part, factor] : llvm::zip_equal(parts, result.factors)) {
      auto number = sdf::parseDecimal(std::string_view(part));
      if (number->negative && number->significand != "0")
        return fail(
            "invalid $sdf_annotate scale_factors; factors must be nonnegative");
      factor = part.trim().str();
    }
  }
  if (!scale.empty() && scale != "FROM_MTM") {
    result.sourceCorner = StringSwitch<std::optional<unsigned>>(scale)
                              .Case("FROM_MINIMUM", 0)
                              .Case("FROM_TYPICAL", 1)
                              .Case("FROM_MAXIMUM", 2)
                              .Default(std::nullopt);
    if (!result.sourceCorner)
      return fail("invalid $sdf_annotate scale_type; expected FROM_MTM, "
                  "FROM_MINIMUM, FROM_TYPICAL, or FROM_MAXIMUM");
  }
  result.logPath = std::move(log);

  // Table 32-5: TOOL_CONTROL takes the value that the simulator selects, as for
  // the min:typ:max expressions of the design.
  result.followsTool = mtm.empty() || mtm == "TOOL_CONTROL";
  const unsigned tool = toolCorner == slang::ast::MinTypMax::Min   ? 0
                        : toolCorner == slang::ast::MinTypMax::Typ ? 1
                                                                   : 2;
  auto corner = StringSwitch<std::optional<unsigned>>(mtm)
                    .Case("", tool)
                    .Case("TOOL_CONTROL", tool)
                    .Case("MINIMUM", 0)
                    .Case("TYPICAL", 1)
                    .Case("MAXIMUM", 2)
                    .Default(std::nullopt);
  if (!corner)
    return fail("invalid $sdf_annotate mtm_spec; expected MINIMUM, "
                "TYPICAL, MAXIMUM, or TOOL_CONTROL");
  result.corner = *corner;
  return true;
}

static const slang::ast::InstanceSymbol *
annotationScope(const slang::ast::CallExpression &call,
                const DesignInventory &inventory,
                const slang::ast::InstanceSymbol *owner) {
  // IEEE 1800-2017 32.9: an explicit module_instance is the annotation root;
  // an omitted (or empty) argument uses the module containing this call.
  const auto &info =
      std::get<slang::ast::CallExpression::SystemCallInfo>(call.subroutine);
  if (call.arguments().size() < 2)
    return owner ? owner : owningInstance(*info.scope, inventory);
  const slang::ast::Expression *argument = call.arguments()[1];
  if (!argument || argument->kind == slang::ast::ExpressionKind::EmptyArgument)
    return owner ? owner : owningInstance(*info.scope, inventory);
  const slang::ast::Symbol *symbol = argument->getSymbolReference();
  return symbol ? symbol->as_if<slang::ast::InstanceSymbol>() : nullptr;
}

static void callDiagnostic(const slang::SourceManager &sourceManager,
                           const slang::ast::CallExpression &call,
                           StringRef severity, const Twine &message) {
  slang::SourceLocation location =
      sourceManager.getFullyExpandedLoc(call.sourceRange.start());
  if (location.valid() && sourceManager.isFileLoc(location))
    errs() << sourceManager.getFileName(location) << ':'
           << sourceManager.getLineNumber(location) << ':'
           << sourceManager.getColumnNumber(location) << ": ";
  errs() << severity << ": " << message << '\n';
}

static bool hasSDFAnnotationToken(const slang::ast::Compilation &compilation) {
  struct Visitor : slang::syntax::SyntaxVisitor<Visitor> {
    bool found = false;

    void handle(const slang::syntax::SyntaxNode &node) {
      if (!found)
        visitDefault(node);
    }

    void visitToken(slang::parsing::Token token) {
      if (token.kind == slang::parsing::TokenKind::SystemIdentifier &&
          token.systemName() == slang::parsing::KnownSystemName::SdfAnnotate)
        found = true;
    }
  } visitor;
  for (const std::shared_ptr<slang::syntax::SyntaxTree> &tree :
       compilation.getSyntaxTrees()) {
    tree->root().visit(visitor);
    if (visitor.found)
      return true;
  }
  return false;
}

/// Writes the records of a file as operations of the SDF dialect.
class SDFMLIRImporter {
public:
  SDFMLIRImporter(StringRef sourceName, mlir::MLIRContext &context)
      : sourceName(sourceName), builder(&context) {}

  mlir::OwningOpRef<mlir::ModuleOp> import(const sdf::RecordFile &file,
                                           sdf::Position at) {
    auto module = mlir::ModuleOp::create(location(at));
    builder.setInsertionPointToStart(module.getBody());
    Attributes headers{named("source", text(sourceName))};
    for (const sdf::RecordHeader &header : file.headers)
      headers.push_back(named(
          header.name, header.value ? mlir::Attribute(delay(*header.value))
                                    : text(header.text)));
    if (file.divider)
      headers.push_back(named("divider", text(StringRef(&*file.divider, 1))));
    if (file.scaleFs) {
      auto unit = StringSwitch<sdf::TimeUnit>(file.scaleUnit)
                      .Case("s", sdf::TimeUnit::Seconds)
                      .Case("ms", sdf::TimeUnit::Milliseconds)
                      .Case("us", sdf::TimeUnit::Microseconds)
                      .Case("ns", sdf::TimeUnit::Nanoseconds)
                      .Case("ps", sdf::TimeUnit::Picoseconds)
                      .Default(sdf::TimeUnit::Femtoseconds);
      headers.push_back(
          named("timescale",
                sdf::TimeScaleAttr::get(builder.getContext(),
                                        decimal(file.scaleAmount), unit)));
    }
    headers.push_back(named("sdf_version", text(file.version)));
    createRegion<sdf::SDFDelayFileOp>(at, headers);
    for (const sdf::RecordCell &cell : file.cells) {
      Attributes attrs{named("cell_type", text(cell.type))};
      if (cell.wildcard)
        attrs.push_back(named("wildcard", builder.getUnitAttr()));
      else if (!cell.instance.empty())
        attrs.push_back(named("instance", text(cell.instance)));
      mlir::OpBuilder::InsertionGuard guard(builder);
      createRegion<sdf::SDFCellOp>(cell.at, attrs);
      for (const sdf::Record &record : cell.records)
        write(record);
    }
    return module;
  }

private:
  using Attributes = SmallVector<mlir::NamedAttribute>;
  using Kind = sdf::Record::Kind;

  mlir::Location location(sdf::Position at) {
    return mlir::FileLineColLoc::get(builder.getContext(), sourceName, at.line,
                                     at.column);
  }
  template <typename Op>
  mlir::Operation *create(sdf::Position at, const Attributes &attributes) {
    mlir::OperationState state(location(at), Op::getOperationName());
    state.addAttributes(attributes);
    return builder.create(state);
  }
  template <typename Op>
  void createRegion(sdf::Position at, const Attributes &attributes) {
    mlir::OperationState state(location(at), Op::getOperationName());
    state.addAttributes(attributes);
    state.addRegion()->push_back(new mlir::Block);
    builder.setInsertionPointToStart(
        &builder.create(state)->getRegion(0).front());
  }

  mlir::NamedAttribute named(StringRef name, mlir::Attribute value) {
    return {builder.getStringAttr(name), value};
  }
  mlir::NamedAttribute named(StringRef name, uint32_t value) {
    return {builder.getStringAttr(name), builder.getI32IntegerAttr(value)};
  }
  mlir::Attribute text(StringRef value) { return builder.getStringAttr(value); }

  sdf::DecimalAttr decimal(StringRef spelling) {
    return spelling.empty()
               ? sdf::DecimalAttr()
               : sdf::DecimalAttr::get(builder.getContext(),
                                       builder.getStringAttr(spelling));
  }
  sdf::DelayValueAttr delay(const sdf::RecordValue &value) {
    auto form = value.triple                 ? sdf::DelayValueForm::Triple
                : value.spellings[1].empty() ? sdf::DelayValueForm::Empty
                                             : sdf::DelayValueForm::Scalar;
    return sdf::DelayValueAttr::get(
        builder.getContext(), form, decimal(value.spellings[0]),
        decimal(value.spellings[1]), decimal(value.spellings[2]));
  }
  mlir::ArrayAttr delays(ArrayRef<sdf::RecordValue> values) {
    SmallVector<mlir::Attribute, 12> attributes;
    for (const sdf::RecordValue &value : values)
      attributes.push_back(delay(value));
    return builder.getArrayAttr(attributes);
  }
  sdf::PortAttr port(const sdf::RecordPort &port) {
    static constexpr sdf::Edge edges[] = {
        sdf::Edge::None,    sdf::Edge::Posedge, sdf::Edge::Negedge,
        sdf::Edge::ZeroOne, sdf::Edge::OneZero, sdf::Edge::ZeroZ,
        sdf::Edge::ZOne,    sdf::Edge::OneZ,    sdf::Edge::ZZero};
    int64_t index = 0;
    StringRef select = port.select;
    // A range is part of the name.
    const bool isBit = select.consume_front("[") && select.consume_back("]") &&
                       !select.getAsInteger(10, index);
    return sdf::PortAttr::get(
        builder.getContext(),
        builder.getStringAttr(isBit ? port.name : port.name + port.select),
        isBit, index, edges[static_cast<size_t>(port.edge)]);
  }
  sdf::ConditionAttr
  condition(const sdf::PathCondition::Expression &expression) {
    SmallVector<mlir::Attribute, 16> tokens;
    for (const std::string &token : expression)
      tokens.push_back(builder.getStringAttr(token));
    return tokens.empty()
               ? sdf::ConditionAttr()
               : sdf::ConditionAttr::get(builder.getContext(),
                                         builder.getArrayAttr(tokens));
  }

  void write(const sdf::Record &record) {
    const auto mode =
        static_cast<uint32_t>(record.increment ? sdf::DelayMode::Increment
                                               : sdf::DelayMode::Absolute);
    Attributes attrs;
    if (record.kind == Kind::Label) {
      create<sdf::SDFLabelOp>(
          record.at, {named("mode", mode), named("name", text(record.name)),
                      named("value", delay(record.values[0]))});
      return;
    }
    if (record.check)
      return writeCheck(record);
    if (record.isPulse()) {
      attrs = {
          named("kind", static_cast<uint32_t>(record.kind == Kind::PathPulse
                                                  ? sdf::PulseKind::Absolute
                                                  : sdf::PulseKind::Percent)),
          named("reject", delay(record.values[0])),
          named("error", delay(record.values[1]))};
      if (record.input) {
        attrs.push_back(named("input", port(*record.input)));
        attrs.push_back(named("output", port(*record.output)));
      }
      create<sdf::SDFPulseOp>(record.at, attrs);
      return;
    }
    attrs = {named("mode", mode), named("delays", delays(record.values))};
    if (record.explicitLimits) {
      SmallVector<bool, 12> fields;
      for (size_t i = 0; i != record.values.size(); ++i)
        fields.push_back(record.explicitLimits & (1u << i));
      attrs.push_back(
          named("pulse_fields", builder.getDenseBoolArrayAttr(fields)));
      attrs.push_back(named("reject_limits", delays(record.reject)));
      attrs.push_back(named("error_limits", delays(record.error)));
    }
    switch (record.kind) {
    case Kind::Interconnect:
      attrs.push_back(named("source_port", port(*record.input)));
      attrs.push_back(named("destination_port", port(*record.output)));
      create<sdf::SDFInterconnectDelayOp>(record.at, attrs);
      return;
    case Kind::Port:
    case Kind::NetDelay:
    case Kind::Device:
      attrs.push_back(named(
          "kind", static_cast<uint32_t>(record.kind == Kind::Port
                                            ? sdf::TerminalDelayKind::Port
                                        : record.kind == Kind::NetDelay
                                            ? sdf::TerminalDelayKind::NetDelay
                                            : sdf::TerminalDelayKind::Device)));
      if (record.output)
        attrs.push_back(named("terminal", port(*record.output)));
      create<sdf::SDFTerminalDelayOp>(record.at, attrs);
      return;
    case Kind::IOPath:
    case Kind::Cond:
    case Kind::CondElse:
      attrs.push_back(
          named("kind", static_cast<uint32_t>(record.kind == Kind::Cond
                                                  ? sdf::PathKind::Cond
                                              : record.kind == Kind::CondElse
                                                  ? sdf::PathKind::CondElse
                                                  : sdf::PathKind::IOPath)));
      attrs.push_back(named("input", port(*record.input)));
      attrs.push_back(named("output", port(*record.output)));
      if (auto guard = condition(record.condition))
        attrs.push_back(named("condition", guard));
      create<sdf::SDFPathDelayOp>(record.at, attrs);
      return;
    default:
      mlir::emitWarning(location(record.at))
          << "SDF " << record.name << " is not supported";
    }
  }

  void writeCheck(const sdf::Record &record) {
    static constexpr sdf::TimingCheckKind kinds[] = {
        sdf::TimingCheckKind::Setup,     sdf::TimingCheckKind::Hold,
        sdf::TimingCheckKind::SetupHold, sdf::TimingCheckKind::Recovery,
        sdf::TimingCheckKind::Removal,   sdf::TimingCheckKind::Recrem,
        sdf::TimingCheckKind::Skew,      sdf::TimingCheckKind::BidirectSkew,
        sdf::TimingCheckKind::Period,    sdf::TimingCheckKind::Width,
        sdf::TimingCheckKind::NoChange};
    const sdf::RecordCheck &check = *record.check;
    SmallVector<mlir::Attribute> events;
    for (const sdf::RecordEvent &event : check.events)
      events.push_back(sdf::TimingEventAttr::get(
          builder.getContext(), port(event.port), condition(event.condition)));
    Attributes attrs{named("kind", static_cast<uint32_t>(
                                       kinds[static_cast<size_t>(check.kind)])),
                     named("events", builder.getArrayAttr(events)),
                     named("limits", delays(record.values))};
    if (auto stamp = condition(check.timestamp))
      attrs.push_back(named("timestamp_condition", stamp));
    if (auto timecheck = condition(check.timecheck))
      attrs.push_back(named("timecheck_condition", timecheck));
    create<sdf::SDFTimingCheckOp>(record.at, attrs);
  }

  StringRef sourceName;
  mlir::OpBuilder builder;
};

using Report = llvm::function_ref<void(sdf::Position, std::string_view)>;

static std::optional<sdf::RecordFile> readRecords(StringRef contents,
                                                  uint64_t maxInputBytes,
                                                  Report report,
                                                  sdf::Position *at = nullptr) {
  sdf::syntax::SDFParser parser(
      std::string_view(contents), maxInputBytes,
      [&](unsigned line, unsigned column, std::string_view message) {
        report({line, column}, message);
      });
  auto root = parser.parse();
  if (!root)
    return std::nullopt;
  if (at)
    *at = {root->line, root->column};
  return sdf::RecordReader(report).read(*root);
}

static void printError(StringRef file, sdf::Position at,
                       std::string_view message) {
  errs() << file << ':' << at.line << ':' << at.column
         << ": error: " << StringRef(message) << '\n';
}

} // namespace

mlir::FailureOr<mlir::OwningOpRef<mlir::ModuleOp>>
importSDF(StringRef sourceName, StringRef contents, mlir::MLIRContext &context,
          bool verifyIR, uint64_t maxInputBytes) {
  context.getOrLoadDialect<sdf::TalosSDFDialect>();
  sdf::Position at;
  auto file = readRecords(
      contents, maxInputBytes,
      [&](sdf::Position at, std::string_view message) {
        printError(sourceName, at, message);
      },
      &at);
  if (!file)
    return mlir::failure();
  auto module = SDFMLIRImporter(sourceName, context).import(*file, at);
  if (verifyIR && mlir::failed(mlir::verify(*module)))
    return mlir::failure();
  return module;
}

std::unique_ptr<SDFCalls>
findSDFCalls(slang::ast::Compilation &compilation,
             const slang::SourceManager &sourceManager,
             const SDFResourceLimits &limits) {
  auto result = std::make_unique<SDFCalls>();
  // The parser has already classified every expanded system-identifier
  // token, including macro expansion and token pasting. Use that compact CST
  // inventory as the pay-for-play gate: ordinary designs never force a full
  // elaborated-AST walk or allocate instance/path maps for SDF.
  if (!hasSDFAnnotationToken(compilation))
    return result;
  // IEEE 1800-2017 32.9 assigns annotation to an elaborated module scope.
  // Inspect the elaborated calls rather than source-buffer spelling: token
  // pasting can create `$sdf_annotate` without that text appearing in any
  // user buffer. The timing-path inventory remains lazy after this gate.
  DesignInventory inventory;
  compilation.getRoot().visit(inventory);
  if (inventory.calls.empty())
    return result;

  struct AnnotationSite {
    const slang::ast::CallExpression *call;
    const slang::ast::InstanceSymbol *scope;
    const slang::ast::ProceduralBlockSymbol *startupBlock;
    std::optional<std::string> filename;
    std::string scopePath;
  };
  SmallVector<AnnotationSite, 2> sites;
  DenseMap<const slang::ast::CallExpression *, unsigned> siteIndex;
  llvm::EquivalenceClasses<unsigned> scopeGroups;
  for (const DesignInventory::AnnotationCall &candidate : inventory.calls) {
    if (const slang::ast::InstanceSymbol *scope =
            annotationScope(*candidate.call, inventory, candidate.owner)) {
      siteIndex[candidate.call] = sites.size();
      scopeGroups.insert(sites.size());
      sites.push_back({candidate.call, scope,
                       inventory.startupBlock.lookup(candidate.call),
                       constantFilename(*candidate.call, inventory),
                       scope->getHierarchicalPath()});
    }
  }
  const uint64_t maxAnnotationApplicationWork = limits.maxApplicationWork;
  size_t annotationApplicationWork = 0;
  DenseSet<const slang::ast::CallExpression *> unorderedCalls;
  auto contains = [](StringRef outer, StringRef inner) {
    return inner == outer || (inner.starts_with(outer) &&
                              inner.drop_front(outer.size()).starts_with("."));
  };
  for (auto [leftIndex, left] : llvm::enumerate(sites)) {
    for (auto [offset, right] :
         llvm::enumerate(ArrayRef(sites).drop_front(leftIndex + 1))) {
      const unsigned rightIndex = leftIndex + 1 + offset;
      if (annotationApplicationWork == maxAnnotationApplicationWork) {
        callDiagnostic(sourceManager, *right.call, "error",
                       "SDF annotation exceeds the limit of its work");
        return nullptr;
      }
      ++annotationApplicationWork;
      if (!contains(left.scopePath, right.scopePath) &&
          !contains(right.scopePath, left.scopePath))
        continue;
      scopeGroups.unionSets(leftIndex, rightIndex);
      if (left.startupBlock && right.startupBlock &&
          left.startupBlock != right.startupBlock) {
        unorderedCalls.insert(left.call);
        unorderedCalls.insert(right.call);
      }
    }
  }
  // IEEE 1800-2023 32.5–32.6:
  // annotations that might update the same delay must keep execution order.
  // An overlapping group that includes runtime work therefore executes all
  // its calls at their procedural sites, including constant filenames.
  DenseSet<unsigned> runtimeGroups;
  for (auto [index, site] : llvm::enumerate(sites))
    if (!site.startupBlock || !site.filename)
      runtimeGroups.insert(scopeGroups.getLeaderValue(index));
  for (const slang::ast::InstanceSymbol *instance : inventory.instances) {
    const std::string path = instance->getHierarchicalPath();
    if (llvm::any_of(sites, [&](const AnnotationSite &site) {
          return contains(site.scopePath, path);
        }))
      result->instances.push_back(instance);
  }

  // Calls can name a file again. After an error it has no contents.
  llvm::StringMap<std::shared_ptr<const sdf::RecordFile>> files;
  uint64_t bytes = 0, entries = 0;
  bool invalid = false;
  auto readFile = [&](const SDFCall &call) {
    auto [found, inserted] = files.try_emplace(call.filename);
    auto &file = found->second;
    if (!inserted) {
      invalid |= !file && !call.late;
      return file;
    }
    // The runtime reports what is wrong with the file of a late call.
    auto fail = [&](const Twine &message) {
      if (call.late) {
        files.erase(call.filename);
      } else {
        callDiagnostic(sourceManager, *call.call, "error", message);
        invalid = true;
      }
      return std::shared_ptr<const sdf::RecordFile>();
    };
    if (files.size() > limits.maxCacheFiles)
      return fail("the design has too many SDF files");
    auto buffer = MemoryBuffer::getFile(call.filename, /*IsText=*/true);
    if (!buffer)
      return fail("could not read SDF file '" + call.filename +
                  "': " + buffer.getError().message());
    StringRef text = (*buffer)->getBuffer();
    if (text.size() > limits.maxFileBytes)
      return fail("SDF file exceeds the " +
                  sdf::syntax::formatByteLimit(limits.maxFileBytes) + " limit");
    if (text.size() > limits.maxCacheBytes - bytes)
      return fail("the SDF files of the design are too large");
    bytes += text.size();
    auto records = readRecords(text, limits.maxFileBytes,
                               [&](sdf::Position at, std::string_view message) {
                                 if (!call.late)
                                   printError(call.filename, at, message);
                               });
    if (!records) {
      if (call.late)
        files.erase(call.filename);
      else
        invalid = true;
      return std::shared_ptr<const sdf::RecordFile>();
    }
    if (records->size() > limits.maxCacheEntries - entries)
      return fail("the SDF files of the design have too many records");
    entries += records->size();
    file = std::make_shared<const sdf::RecordFile>(std::move(*records));
    return file;
  };

  SmallVector<const slang::ast::CallExpression *> ordered;
  for (const slang::ast::CallExpression *call : inventory.orderedStartupCalls)
    if (inventory.callOwner.contains(call))
      ordered.push_back(call);
  for (const DesignInventory::AnnotationCall &call : inventory.calls)
    if (!inventory.startupCalls.contains(call.call))
      ordered.push_back(call.call);
  // The calls of one block run in their order (32.5, 32.6). Those of separate
  // blocks change separate parts of the design.
  std::vector<SDFCall> late;
  for (const slang::ast::CallExpression *call : ordered) {
    auto fail = [&](const Twine &message) {
      callDiagnostic(sourceManager, *call, "error", message);
      invalid = true;
    };
    if (call->arguments().size() > 7) {
      fail("$sdf_annotate accepts at most seven arguments");
      continue;
    }
    auto site = siteIndex.find(call);
    if (site == siteIndex.end()) {
      fail("$sdf_annotate requires an elaborated module scope");
      continue;
    }
    const AnnotationSite &info = sites[site->second];
    SDFCall entry;
    entry.call = call;
    entry.scope = info.scope;
    entry.late =
        runtimeGroups.contains(scopeGroups.getLeaderValue(site->second));
    if (!entry.late && unorderedCalls.contains(call)) {
      fail("static $sdf_annotate cannot order calls across multiple initial "
           "blocks with overlapping scopes");
      continue;
    }
    if (!readControls(entry, sourceManager,
                      compilation.getOptions().minTypMax)) {
      invalid = true;
      continue;
    }
    if (info.filename) {
      entry.filename = *info.filename;
      entry.file = readFile(entry);
    }
    (entry.late ? late : result->calls).push_back(std::move(entry));
  }
  if (invalid)
    return nullptr;
  llvm::move(late, std::back_inserter(result->calls));
  return result;
}

} // namespace talos::frontend
