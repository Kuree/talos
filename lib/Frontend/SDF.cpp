//===- SDF.cpp - Static Standard Delay Format annotation -----------------===//

#include "SDF.h"

#include "talos/Dialect/SDF/SDFOps.h"
#include "talos/Frontend/SDF.h"
#include "talos/Runtime/SDFAnnotationLog.h"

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
#include "slang/ast/symbols/SpecifySymbols.h"
#include "slang/ast/symbols/SubroutineSymbols.h"
#include "slang/ast/symbols/VariableSymbols.h"
#include "slang/parsing/KnownSystemName.h"
#include "slang/syntax/SyntaxTree.h"
#include "slang/syntax/SyntaxVisitor.h"
#include "slang/text/CharInfo.h"
#include "slang/text/SourceManager.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace llvm;

namespace talos::frontend {
namespace {

struct SDFNode {
  enum class Kind { Atom, String, List } kind = Kind::Atom;
  std::string text;
  std::vector<SDFNode> children;
  unsigned line = 1;
  unsigned column = 1;
};

/// Spell a byte limit the way its diagnostics name it, e.g. "64 MiB".
std::string formatByteLimit(uint64_t bytes) {
  constexpr uint64_t mebibyte = 1024 * 1024;
  if (bytes && bytes % mebibyte == 0)
    return (Twine(bytes / mebibyte) + " MiB").str();
  return (Twine(bytes) + "-byte").str();
}

class SDFParser {
public:
  SDFParser(StringRef filename, StringRef input, uint64_t maxInputBytes)
      : filename(filename), input(input), maxInputBytes(maxInputBytes) {}

  std::optional<SDFNode> parse() {
    if (input.size() > maxInputBytes) {
      error(1, 1,
            Twine("SDF input exceeds the supported ") +
                formatByteLimit(maxInputBytes) + " limit");
      return std::nullopt;
    }
    skipTrivia();
    std::optional<SDFNode> result = parseNode();
    skipTrivia();
    if (result && cursor != input.size())
      error(line, column, "unexpected text after DELAYFILE");
    return failed ? std::nullopt : result;
  }

private:
  void error(unsigned errorLine, unsigned errorColumn, const Twine &message) {
    errs() << filename << ':' << errorLine << ':' << errorColumn
           << ": error: " << message << '\n';
    failed = true;
  }

  char peek(size_t offset = 0) const {
    return cursor + offset < input.size() ? input[cursor + offset] : '\0';
  }

  char consume() {
    char value = peek();
    if (!value)
      return value;
    ++cursor;
    if (value == '\n') {
      ++line;
      column = 1;
    } else {
      ++column;
    }
    return value;
  }

  void skipTrivia() {
    while (true) {
      while (std::isspace(static_cast<unsigned char>(peek())))
        consume();
      if (peek() == '/' && peek(1) == '/') {
        while (peek() && consume() != '\n')
          ;
        continue;
      }
      if (peek() == '/' && peek(1) == '*') {
        unsigned startLine = line;
        unsigned startColumn = column;
        consume();
        consume();
        while (peek() && !(peek() == '*' && peek(1) == '/'))
          consume();
        if (!peek()) {
          error(startLine, startColumn, "unterminated block comment");
          return;
        }
        consume();
        consume();
        continue;
      }
      break;
    }
  }

  std::optional<SDFNode> parseNode(unsigned depth = 0) {
    constexpr size_t maxNodes = 1'000'000;
    if (++nodes > maxNodes) {
      error(line, column, "SDF input exceeds the supported node limit");
      return std::nullopt;
    }
    skipTrivia();
    unsigned startLine = line;
    unsigned startColumn = column;
    if (!peek()) {
      error(startLine, startColumn, "expected SDF form");
      return std::nullopt;
    }
    if (peek() == '(') {
      constexpr unsigned maxNestingDepth = 64;
      if (depth == maxNestingDepth) {
        error(startLine, startColumn,
              "SDF nesting exceeds the supported limit of 64 lists");
        return std::nullopt;
      }
      consume();
      SDFNode result{SDFNode::Kind::List, {}, {}, startLine, startColumn};
      skipTrivia();
      while (peek() && peek() != ')') {
        std::optional<SDFNode> child = parseNode(depth + 1);
        if (!child)
          return std::nullopt;
        result.children.push_back(std::move(*child));
        skipTrivia();
      }
      if (peek() != ')') {
        error(startLine, startColumn, "unterminated SDF list");
        return std::nullopt;
      }
      consume();
      return result;
    }
    if (peek() == '"') {
      consume();
      std::string value;
      while (peek() && peek() != '"') {
        char current = consume();
        if (current == '\\' && peek())
          current = consume();
        value.push_back(current);
      }
      if (peek() != '"') {
        error(startLine, startColumn, "unterminated SDF string");
        return std::nullopt;
      }
      consume();
      return SDFNode{
          SDFNode::Kind::String, std::move(value), {}, startLine, startColumn};
    }
    std::string value;
    while (peek() && !std::isspace(static_cast<unsigned char>(peek())) &&
           peek() != '(' && peek() != ')')
      value.push_back(consume());
    if (value.empty()) {
      error(startLine, startColumn, "expected SDF token");
      return std::nullopt;
    }
    return SDFNode{
        SDFNode::Kind::Atom, std::move(value), {}, startLine, startColumn};
  }

  StringRef filename;
  StringRef input;
  uint64_t maxInputBytes;
  size_t cursor = 0;
  unsigned line = 1;
  unsigned column = 1;
  bool failed = false;
  size_t nodes = 0;
};

static bool keyword(const SDFNode &node, StringRef expected) {
  return node.kind == SDFNode::Kind::Atom &&
         StringRef(node.text).equals_insensitive(expected);
}

static const SDFNode *formHead(const SDFNode &node, StringRef expected) {
  if (node.kind != SDFNode::Kind::List || node.children.empty() ||
      !keyword(node.children.front(), expected))
    return nullptr;
  return &node;
}

struct ExactDecimal {
  bool negative = false;
  // The shared typed importer retains the source spelling; canonicalize only
  // in this production consumer, immediately before target-precision folding.
  std::string significand = "0";
  int64_t exponent10 = 0;
};

static std::optional<ExactDecimal> parseDecimal(StringRef spelling) {
  spelling = spelling.trim();
  if (spelling.empty())
    return std::nullopt;
  bool negative = spelling.front() == '-';
  if (negative || spelling.front() == '+')
    spelling = spelling.drop_front();
  StringRef mantissa = spelling;
  int64_t exponent = 0;
  size_t exponentAt = spelling.find_first_of("eE");
  if (exponentAt != StringRef::npos) {
    if (spelling.drop_front(exponentAt + 1).contains_insensitive("e"))
      return std::nullopt;
    mantissa = spelling.take_front(exponentAt);
    StringRef exponentText = spelling.drop_front(exponentAt + 1);
    if (exponentText.empty())
      return std::nullopt;
    bool exponentNegative = exponentText.front() == '-';
    if (exponentNegative || exponentText.front() == '+')
      exponentText = exponentText.drop_front();
    if (exponentText.empty())
      return std::nullopt;
    uint64_t magnitude = 0;
    bool exponentOverflow = false;
    for (char value : exponentText) {
      if (!std::isdigit(static_cast<unsigned char>(value)))
        return std::nullopt;
      unsigned digit = static_cast<unsigned>(value - '0');
      if (magnitude >
          (static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) - digit) /
              10) {
        exponentOverflow = true;
      } else if (!exponentOverflow) {
        magnitude = magnitude * 10 + digit;
      }
    }
    if (exponentOverflow)
      exponent = exponentNegative ? std::numeric_limits<int64_t>::min()
                                  : std::numeric_limits<int64_t>::max();
    else
      exponent = exponentNegative ? -static_cast<int64_t>(magnitude)
                                  : static_cast<int64_t>(magnitude);
  }
  size_t dot = mantissa.find('.');
  if (dot != StringRef::npos && mantissa.drop_front(dot + 1).contains('.'))
    return std::nullopt;
  StringRef whole =
      dot == StringRef::npos ? mantissa : mantissa.take_front(dot);
  StringRef fraction =
      dot == StringRef::npos ? StringRef{} : mantissa.drop_front(dot + 1);
  if (whole.empty() && fraction.empty())
    return std::nullopt;
  std::string digits = (whole + fraction).str();
  for (char value : digits) {
    if (!std::isdigit(static_cast<unsigned char>(value)))
      return std::nullopt;
  }
  size_t firstNonzero = digits.find_first_not_of('0');
  if (firstNonzero == std::string::npos)
    return ExactDecimal{negative, "0", 0};
  digits.erase(0, firstNonzero);
  size_t trailingZeros = 0;
  while (digits.size() > 1 && digits.back() == '0') {
    digits.pop_back();
    ++trailingZeros;
  }
  // Clause 32 decimals remain exact, but work is deterministically bounded.
  constexpr size_t maxSignificantDecimalDigits = 16 * 1024;
  if (digits.size() > maxSignificantDecimalDigits)
    return std::nullopt;
  int64_t scale = exponent;
  auto addScale = [&](size_t amount) {
    if (amount > static_cast<size_t>(std::numeric_limits<int64_t>::max()) ||
        scale >
            std::numeric_limits<int64_t>::max() - static_cast<int64_t>(amount))
      scale = std::numeric_limits<int64_t>::max();
    else
      scale += static_cast<int64_t>(amount);
  };
  auto subtractScale = [&](size_t amount) {
    if (amount > static_cast<size_t>(std::numeric_limits<int64_t>::max()) ||
        scale <
            std::numeric_limits<int64_t>::min() + static_cast<int64_t>(amount))
      scale = std::numeric_limits<int64_t>::min();
    else
      scale -= static_cast<int64_t>(amount);
  };
  subtractScale(fraction.size());
  addScale(trailingZeros);
  return ExactDecimal{negative, std::move(digits), scale};
}

static std::optional<unsigned> powerOfTenOrder(uint64_t value) {
  unsigned order = 0;
  while (value > 1 && value % 10 == 0) {
    value /= 10;
    ++order;
  }
  return value == 1 ? std::optional<unsigned>(order) : std::nullopt;
}

static int64_t addDecimalOrder(int64_t exponent, int64_t adjustment) {
  if (adjustment > 0 &&
      exponent > std::numeric_limits<int64_t>::max() - adjustment)
    return std::numeric_limits<int64_t>::max();
  if (adjustment < 0 &&
      exponent < std::numeric_limits<int64_t>::min() - adjustment)
    return std::numeric_limits<int64_t>::min();
  return exponent + adjustment;
}

static ExactDecimal multiplyDecimal(const ExactDecimal &value,
                                    const ExactDecimal &factor) {
  if (value.significand == "0" || factor.significand == "0")
    return {};
  bool negative = value.negative != factor.negative;
  int64_t exponent = addDecimalOrder(value.exponent10, factor.exponent10);
  if (factor.significand == "1")
    return {negative, value.significand, exponent};
  // Four bits per decimal digit are sufficient for the product.
  unsigned width = 4 * (value.significand.size() + factor.significand.size());
  APInt product = APInt(width, value.significand, 10) *
                  APInt(width, factor.significand, 10);
  SmallString<32> digits;
  product.toString(digits, 10, /*Signed=*/false);
  return {negative, digits.str().str(), exponent};
}

static std::optional<uint64_t> parseBoundedDecimal(StringRef digits,
                                                   uint64_t limit) {
  uint64_t result = 0;
  for (char value : digits) {
    unsigned digit = static_cast<unsigned>(value - '0');
    if (digit > limit || result > (limit - digit) / 10)
      return std::nullopt;
    result = result * 10 + digit;
  }
  return result;
}

/// Round canonical `significand * 10^order` half upward to a bounded integer.
/// Decimal-order classification makes the residual arithmetic at most 19
/// digits even for adversarially long exponent spellings.
static std::optional<uint64_t>
roundDecimalToLimit(const ExactDecimal &value, int64_t order, uint64_t limit) {
  StringRef digits = value.significand;
  if (digits == "0")
    return 0;
  size_t limitDigits = std::to_string(limit).size();
  if (order >= 0) {
    uint64_t zeroCount = static_cast<uint64_t>(order);
    if (zeroCount > limitDigits || digits.size() > limitDigits - zeroCount)
      return std::nullopt;
    std::optional<uint64_t> result = parseBoundedDecimal(digits, limit);
    if (!result)
      return std::nullopt;
    for (uint64_t index = 0; index < zeroCount; ++index) {
      if (*result > limit / 10)
        return std::nullopt;
      *result *= 10;
    }
    return result;
  }
  uint64_t discarded = order == std::numeric_limits<int64_t>::min()
                           ? uint64_t(std::numeric_limits<int64_t>::max()) + 1
                           : static_cast<uint64_t>(-order);
  if (discarded > digits.size())
    return 0;
  size_t kept = digits.size() - static_cast<size_t>(discarded);
  if (kept > limitDigits)
    return std::nullopt;
  std::optional<uint64_t> result =
      parseBoundedDecimal(digits.take_front(kept), limit);
  if (!result)
    return std::nullopt;
  if (kept < digits.size() && digits[kept] >= '5') {
    if (*result == limit)
      return std::nullopt;
    ++*result;
  }
  return result;
}

static std::optional<uint64_t>
scaleDecimalExactlyToLimit(const ExactDecimal &value, int64_t order,
                           uint64_t limit) {
  if (value.significand == "0")
    return 0;
  // parseDecimal transfers every significand trailing zero to exponent10, so
  // a remaining negative order is necessarily a non-integral femtosecond.
  if (order < 0)
    return std::nullopt;
  return roundDecimalToLimit(value, order, limit);
}

static uint64_t timeScaleValueFemtoseconds(slang::TimeScaleValue value) {
  uint64_t unit = 1;
  switch (value.unit) {
  case slang::TimeUnit::Seconds:
    unit = UINT64_C(1'000'000'000'000'000);
    break;
  case slang::TimeUnit::Milliseconds:
    unit = UINT64_C(1'000'000'000'000);
    break;
  case slang::TimeUnit::Microseconds:
    unit = UINT64_C(1'000'000'000);
    break;
  case slang::TimeUnit::Nanoseconds:
    unit = UINT64_C(1'000'000);
    break;
  case slang::TimeUnit::Picoseconds:
    unit = UINT64_C(1'000);
    break;
  case slang::TimeUnit::Femtoseconds:
    break;
  }
  return unit * static_cast<uint64_t>(value.magnitude);
}

static std::optional<int64_t> roundDelay(const ExactDecimal &delay,
                                         uint64_t sdfUnitFs,
                                         uint64_t targetPrecisionFs) {
  if (targetPrecisionFs == 0)
    return std::nullopt;
  if (delay.significand == "0")
    return 0;
  std::optional<unsigned> unitOrder = powerOfTenOrder(sdfUnitFs);
  std::optional<unsigned> precisionOrder = powerOfTenOrder(targetPrecisionFs);
  if (!unitOrder || !precisionOrder)
    return std::nullopt;
  int adjustment =
      static_cast<int>(*unitOrder) - static_cast<int>(*precisionOrder);
  int64_t order = addDecimalOrder(delay.exponent10, adjustment);
  uint64_t magnitudeLimit =
      delay.negative
          ? static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1
          : static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
  uint64_t stepLimit = magnitudeLimit / targetPrecisionFs;
  std::optional<uint64_t> steps = roundDecimalToLimit(delay, order, stepLimit);
  if (!steps)
    return std::nullopt;
  // IEEE 1800-2017 3.14.1 rounds a time value to the destination scope's
  // precision before simulation. Keep this calculation rational so decimal
  // SDF text cannot pick up binary floating-point error at a half quantum.
  uint64_t femtoseconds = *steps * targetPrecisionFs;
  if (!delay.negative)
    return static_cast<int64_t>(femtoseconds);
  if (femtoseconds ==
      static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1)
    return std::numeric_limits<int64_t>::min();
  return -static_cast<int64_t>(femtoseconds);
}

struct ParsedIOPath {
  struct Port {
    std::string name;
    std::optional<int32_t> index;
  };
  /// One operand or operator of a postfix SDF condition. The list is empty when
  /// the construct has no condition.
  struct ConditionToken {
    sdf::ConditionOpcode opcode = sdf::ConditionOpcode::Port;
    Port port;
    int64_t constant = 0;
  };
  using Condition = SmallVector<ConditionToken, 4>;

  Port input;
  Port output;
  // (COND condition (IOPATH ...)) and (CONDELSE (IOPATH ...)), IEEE 1800-2023
  // Table 32-1.
  Condition condition;
  bool condElse = false;
  // (DEVICE [output] ...) annotates every path to the module outputs, or to
  // the named one, whatever its input (Table 32-1).
  bool device = false;
  SDFAnnotationDatabase::DelayAnnotation::Kind kind =
      SDFAnnotationDatabase::DelayAnnotation::Kind::Absolute;
  std::optional<slang::ast::EdgeKind> edge;
  struct DelayValue {
    sdf::DelayValueForm form = sdf::DelayValueForm::Empty;
    std::optional<ExactDecimal> min;
    std::optional<ExactDecimal> typ;
    std::optional<ExactDecimal> max;
  };
  SmallVector<DelayValue, 12> delays;
  SmallVector<DelayValue, 0> rejectLimits, errorLimits;
  uint16_t pulseFields = 0;
  unsigned line = 1;
  unsigned column = 1;
};

/// One SDF TIMINGCHECK record (IEEE 1800-2023 32.4.2).
struct ParsedTimingCheck {
  sdf::TimingCheckKind kind = sdf::TimingCheckKind::Setup;
  SmallVector<ParsedIOPath::Port, 2> events;
  SmallVector<sdf::Edge, 2> edges;
  SmallVector<ParsedIOPath::Condition, 2> conditions;
  ParsedIOPath::Condition timestampCondition;
  ParsedIOPath::Condition timecheckCondition;
  SmallVector<ParsedIOPath::DelayValue, 2> limits;
  unsigned line = 1;
  unsigned column = 1;
};

/// One SDF LABEL entry (IEEE 1800-2023 32.4.3).
struct ParsedLabel {
  std::string name;
  SDFAnnotationDatabase::DelayAnnotation::Kind kind =
      SDFAnnotationDatabase::DelayAnnotation::Kind::Absolute;
  ParsedIOPath::DelayValue value;
  unsigned line = 1;
  unsigned column = 1;
};

/// One SDF PATHPULSE record (IEEE 1800-2023 30.7.3, 32.4.1).
struct ParsedPulse {
  std::optional<ParsedIOPath::Port> input;
  std::optional<ParsedIOPath::Port> output;
  // PATHPULSEPERCENT gives percentages of each transition delay.
  bool percent = false;
  ParsedIOPath::DelayValue reject;
  ParsedIOPath::DelayValue error;
  unsigned line = 1;
  unsigned column = 1;
};

/// One SDF INTERCONNECT, or PORT when `source` is empty (IEEE 1800-2023
/// 32.4.4). The delays are the rise, fall, and turn-off values.
struct ParsedInterconnect {
  std::optional<ParsedIOPath::Port> source;
  ParsedIOPath::Port load;
  SDFAnnotationDatabase::DelayAnnotation::Kind kind =
      SDFAnnotationDatabase::DelayAnnotation::Kind::Absolute;
  SmallVector<ParsedIOPath::DelayValue, 3> delays;
  unsigned line = 1;
  unsigned column = 1;
};

struct ParsedCell {
  struct UnsupportedTimingData {
    std::string description;
    unsigned line = 1;
    unsigned column = 1;
  };

  std::string cellType;
  std::string instance;
  bool wildcard = false;
  SmallVector<ParsedIOPath, 4> paths;
  SmallVector<ParsedTimingCheck, 2> timingChecks;
  SmallVector<ParsedLabel, 2> labels;
  SmallVector<ParsedPulse, 2> pulses;
  SmallVector<ParsedInterconnect, 2> interconnects;
  SmallVector<UnsupportedTimingData, 2> unsupportedTimingData;
  unsigned line = 1;
  unsigned column = 1;
};

struct ParsedSDF {
  uint64_t timeScaleFs = 0;
  char divider = '/';
  SmallVector<ParsedCell, 8> cells;
};

static std::optional<size_t> countParsedSDFEntries(const ParsedSDF &sdf) {
  size_t count = 1;
  auto add = [&](size_t amount) {
    if (amount > std::numeric_limits<size_t>::max() - count)
      return false;
    count += amount;
    return true;
  };
  for (const ParsedCell &cell : sdf.cells) {
    if (!add(1) || !add(cell.paths.size()) || !add(cell.timingChecks.size()) ||
        !add(cell.labels.size()) || !add(cell.pulses.size()) ||
        !add(cell.interconnects.size()) ||
        !add(cell.unsupportedTimingData.size()))
      return std::nullopt;
    for (const ParsedIOPath &path : cell.paths)
      if (!add(path.delays.size()) || !add(path.rejectLimits.size()) ||
          !add(path.errorLimits.size()))
        return std::nullopt;
  }
  return count;
}

struct DesignInventory
    : slang::ast::ASTVisitor<DesignInventory, slang::ast::VisitFlags::AllGood> {
  struct AnnotationCall {
    const slang::ast::CallExpression *call;
    const slang::ast::InstanceSymbol *owner;
  };

  StringMap<const slang::ast::InstanceSymbol *> instances;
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
      instances[instance.getHierarchicalPath()] = &instance;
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

struct TimingPathInventory
    : slang::ast::ASTVisitor<TimingPathInventory,
                             slang::ast::VisitFlags::AllGood> {
  SmallVector<const slang::ast::TimingPathSymbol *, 4> paths;

  void handle(const slang::ast::TimingPathSymbol &path) {
    paths.push_back(&path);
  }
  void handle(const slang::ast::InstanceSymbol &) {}
};

struct SpecifyInventory
    : slang::ast::ASTVisitor<SpecifyInventory, slang::ast::VisitFlags::AllGood> {
  SmallVector<const slang::ast::SystemTimingCheckSymbol *, 4> checks;
  SmallVector<const slang::ast::SpecparamSymbol *, 4> specparams;

  void handle(const slang::ast::SystemTimingCheckSymbol &check) {
    checks.push_back(&check);
  }
  void handle(const slang::ast::SpecparamSymbol &specparam) {
    if (!specparam.name.starts_with("PATHPULSE$"))
      specparams.push_back(&specparam);
  }
  void handle(const slang::ast::InstanceSymbol &) {}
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

enum class SDFMTMSelection { Minimum, Typical, Maximum, ToolControl };

struct SDFScaleFactors {
  std::array<std::optional<ExactDecimal>, 3> byCorner;
  std::optional<SDFMTMSelection> source;
};

static std::optional<SDFMTMSelection>
annotationMTMSelection(const slang::ast::CallExpression &call,
                       const slang::SourceManager &sourceManager,
                       std::optional<std::string> &logFilename,
                       SDFScaleFactors &scaling) {
  OptionalStringArgument config = constantOptionalString(call, 2);
  OptionalStringArgument log = constantOptionalString(call, 3);
  OptionalStringArgument mtm = constantOptionalString(call, 4);
  OptionalStringArgument factors = constantOptionalString(call, 5);
  OptionalStringArgument scale = constantOptionalString(call, 6);
  if (!config.valid || !log.valid || !mtm.valid || !factors.valid ||
      !scale.valid) {
    callDiagnostic(sourceManager, call, "error",
                   "$sdf_annotate control arguments must be constant strings");
    return std::nullopt;
  }
  if (config.value && !config.value->empty()) {
    callDiagnostic(sourceManager, call, "error",
                   "static $sdf_annotate does not support a nonempty "
                   "config_file argument");
    return std::nullopt;
  }
  // IEEE 1800-2023 32.9 and Table 32-6 (lrm-2023.txt:61531–61538,
  // 61555–61565): each destination corner has its own scale factor and
  // scale_type can supply the same source corner for all three.
  if (factors.value && !factors.value->empty()) {
    SmallVector<StringRef, 3> values;
    StringRef(*factors.value).split(values, ':');
    if (values.size() == scaling.byCorner.size())
      for (auto [index, value] : llvm::enumerate(values))
        scaling.byCorner[index] = parseDecimal(value);
    if (llvm::any_of(scaling.byCorner,
                     [](const auto &factor) { return !factor; })) {
      callDiagnostic(sourceManager, call, "error",
                     "invalid $sdf_annotate scale_factors; expected three "
                     "decimals separated by colons");
      return std::nullopt;
    }
    // Keep the sign of each SDF timing value when changing its magnitude.
    if (llvm::any_of(scaling.byCorner, [](const auto &factor) {
          return factor->negative && factor->significand != "0";
        })) {
      callDiagnostic(
          sourceManager, call, "error",
          "invalid $sdf_annotate scale_factors; factors must be nonnegative");
      return std::nullopt;
    }
  }
  if (scale.value && !scale.value->empty() && *scale.value != "FROM_MTM") {
    scaling.source = StringSwitch<std::optional<SDFMTMSelection>>(*scale.value)
                         .Case("FROM_MINIMUM", SDFMTMSelection::Minimum)
                         .Case("FROM_TYPICAL", SDFMTMSelection::Typical)
                         .Case("FROM_MAXIMUM", SDFMTMSelection::Maximum)
                         .Default(std::nullopt);
    if (!scaling.source) {
      callDiagnostic(sourceManager, call, "error",
                     "invalid $sdf_annotate scale_type; expected FROM_MTM, "
                     "FROM_MINIMUM, FROM_TYPICAL, or FROM_MAXIMUM");
      return std::nullopt;
    }
  }

  if (log.value && !log.value->empty())
    logFilename = std::move(log.value);

  // IEEE 1800-2023 32.9, Table 32-5: mtm_spec selects one member of every
  // min:typ:max triple. Only an omitted argument defaults to TOOL_CONTROL;
  // an explicitly supplied string must be one of the four table keywords.
  if (!mtm.value)
    return SDFMTMSelection::ToolControl;
  StringRef spelling = *mtm.value;
  auto selection = StringSwitch<std::optional<SDFMTMSelection>>(spelling)
                       .Case("TOOL_CONTROL", SDFMTMSelection::ToolControl)
                       .Case("TYPICAL", SDFMTMSelection::Typical)
                       .Case("MINIMUM", SDFMTMSelection::Minimum)
                       .Case("MAXIMUM", SDFMTMSelection::Maximum)
                       .Default(std::nullopt);
  if (!selection)
    callDiagnostic(sourceManager, call, "error",
                   "invalid $sdf_annotate mtm_spec; expected MINIMUM, "
                   "TYPICAL, MAXIMUM, or TOOL_CONTROL");
  return selection;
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

struct SDFPathComponent {
  std::string name;
  StringRef indices;
};

static SmallVector<SDFPathComponent, 4> parseSDFPath(StringRef value,
                                                     char divider) {
  SmallVector<SDFPathComponent, 4> path;
  while (!value.empty()) {
    std::string name;
    size_t indices = StringRef::npos;
    size_t end = 0;
    // The existing reader also accepts dot-separated hierarchy when the
    // SDF header selects '/'. Escaped dots stay in the current name.
    for (; end < value.size() && value[end] != divider && value[end] != '.';
         ++end) {
      char character = value[end];
      if (character == '\\') {
        if (end + 1 == value.size())
          return {};
        character = value[++end];
      } else if (character == '[' && indices == StringRef::npos) {
        indices = end;
      }
      if (indices == StringRef::npos)
        name.push_back(character);
    }
    if (name.empty() || (end < value.size() && end + 1 == value.size()))
      return {};
    path.push_back({std::move(name), indices == StringRef::npos
                                         ? StringRef()
                                         : value.slice(indices, end)});
    value = value.drop_front(std::min(end + 1, value.size()));
  }
  return path;
}

static std::string normalizeInstance(StringRef value, char divider) {
  // IEEE 1497-2001 3.2.5, 3.2.7 and 3.2.8 distinguish character escapes
  // from bit indices and hierarchy dividers. Use the escaped SystemVerilog
  // identifier spelling of IEEE 1800-2023 5.6.1 (lrm-2023.txt:4140–4148).
  std::string result;
  for (const auto &[name, indices] : parseSDFPath(value, divider)) {
    if (!result.empty())
      result.push_back('.');
    bool escaped = !name.empty() &&
                   (!slang::isValidCIdChar(name.front()) ||
                    slang::isDecimalDigit(name.front()) ||
                    llvm::any_of(StringRef(name).drop_front(), [](char c) {
                      return !slang::isValidCIdChar(c) && c != '$';
                    }));
    if (escaped)
      result.push_back('\\');
    result.append(name);
    if (escaped)
      result.push_back(' ');
    result.append(indices);
  }
  return result;
}

static bool terminalMatches(const slang::ast::Symbol &path,
                            const slang::ast::Expression *expression,
                            const ParsedIOPath::Port &annotation) {
  const slang::ast::Symbol *symbol =
      expression ? expression->getSymbolReference() : nullptr;
  if (!symbol || symbol->name != annotation.name)
    return false;
  if (!annotation.index)
    return expression->kind != slang::ast::ExpressionKind::ElementSelect &&
           expression->kind != slang::ast::ExpressionKind::RangeSelect;
  if (expression->kind != slang::ast::ExpressionKind::ElementSelect)
    return false;
  slang::ast::EvalContext context(path);
  slang::ConstantValue selected =
      expression->as<slang::ast::ElementSelectExpression>().selector().eval(
          context);
  if (!selected || !selected.isInteger() || selected.integer().hasUnknown())
    return false;
  std::optional<int32_t> value = selected.integer().as<int32_t>();
  return value && *value == *annotation.index;
}

/// IEEE 1800-2023 32.4.1, 32.4.2: an SDF condition matches a SystemVerilog
/// condition with the same operators and operands. Walk the postfix tokens from
/// the end, so the operator of `source` comes first and its right operand next.
static bool conditionTokensMatch(const slang::ast::Symbol &scope,
                                 const slang::ast::Expression &source,
                                 ArrayRef<ParsedIOPath::ConditionToken> tokens,
                                 size_t &cursor) {
  if (cursor == 0)
    return false;
  const ParsedIOPath::ConditionToken &token = tokens[--cursor];
  const slang::ast::Expression *expression = &source;
  while (const auto *conversion =
             expression->as_if<slang::ast::ConversionExpression>()) {
    if (!conversion->isImplicit())
      break;
    expression = &conversion->operand();
  }
  using Binary = slang::ast::BinaryOperator;
  auto binaryMatches = [&](std::initializer_list<Binary> operators) {
    const auto *binary = expression->as_if<slang::ast::BinaryExpression>();
    return binary && llvm::is_contained(operators, binary->op) &&
           conditionTokensMatch(scope, binary->right(), tokens, cursor) &&
           conditionTokensMatch(scope, binary->left(), tokens, cursor);
  };
  switch (token.opcode) {
  case sdf::ConditionOpcode::Port:
    return terminalMatches(scope, expression, token.port);
  case sdf::ConditionOpcode::Constant: {
    slang::ast::EvalContext context(scope);
    slang::ConstantValue value = expression->eval(context);
    if (!value || !value.isInteger() || value.integer().hasUnknown())
      return false;
    std::optional<int64_t> constant = value.integer().as<int64_t>();
    return constant && *constant == token.constant;
  }
  case sdf::ConditionOpcode::Not: {
    const auto *unary = expression->as_if<slang::ast::UnaryExpression>();
    return unary &&
           (unary->op == slang::ast::UnaryOperator::LogicalNot ||
            unary->op == slang::ast::UnaryOperator::BitwiseNot) &&
           conditionTokensMatch(scope, unary->operand(), tokens, cursor);
  }
  case sdf::ConditionOpcode::And:
    return binaryMatches({Binary::BinaryAnd, Binary::LogicalAnd});
  case sdf::ConditionOpcode::Or:
    return binaryMatches({Binary::BinaryOr, Binary::LogicalOr});
  case sdf::ConditionOpcode::Xor:
    return binaryMatches({Binary::BinaryXor});
  case sdf::ConditionOpcode::Eq:
    return binaryMatches({Binary::Equality});
  case sdf::ConditionOpcode::Ne:
    return binaryMatches({Binary::Inequality});
  case sdf::ConditionOpcode::CaseEq:
    return binaryMatches({Binary::CaseEquality});
  case sdf::ConditionOpcode::CaseNe:
    return binaryMatches({Binary::CaseInequality});
  }
  return false;
}

/// An SDF construct with no condition places no requirement (32.4.2), but one
/// with a condition needs the same condition on the SystemVerilog side.
static bool conditionMatches(const slang::ast::Symbol &scope,
                             const slang::ast::Expression *source,
                             const ParsedIOPath::Condition &condition) {
  if (condition.empty())
    return true;
  size_t cursor = condition.size();
  return source && conditionTokensMatch(scope, *source, condition, cursor) &&
         cursor == 0;
}

static bool pathMatches(const slang::ast::TimingPathSymbol &path,
                        const ParsedIOPath &annotation) {
  auto inputs = path.getInputs();
  auto outputs = path.getOutputs();
  if (annotation.device)
    return annotation.output.name.empty() ||
           (outputs.size() == 1 &&
            terminalMatches(path, outputs.front(), annotation.output));
  // IEEE 1800-2017 32.4.1 identifies IOPATH by its input and output port
  // specifications. A full-connection `(a,b *> y)` is one shared path, so
  // annotating only `a -> y` would also mutate b's delay. This first tranche
  // therefore accepts only an exact one-input / one-output path identity.
  if (inputs.size() != 1 || outputs.size() != 1 ||
      !terminalMatches(path, inputs.front(), annotation.input) ||
      !terminalMatches(path, outputs.front(), annotation.output))
    return false;
  // IEEE 1800-2017 32.4.1: an edge-qualified SDF IOPATH annotates only a
  // path with the same edge. An unqualified IOPATH can annotate conditional
  // and nonconditional declarations between the named terminals.
  if (annotation.edge && path.edgeIdentifier != *annotation.edge)
    return false;
  // IEEE 1800-2023 Table 32-1: COND annotates the conditional path with that
  // condition and CONDELSE the ifnone path.
  if (annotation.condElse)
    return path.isStateDependent && !path.getConditionExpr();
  return conditionMatches(path, path.getConditionExpr(), annotation.condition);
}

/// Select the MTM member and round it to the target precision. An empty SDF
/// field leaves `out` empty (IEEE 1800-2023 32.3). False on a rounding failure.
static const std::optional<ExactDecimal> &
selectDecimal(const ParsedIOPath::DelayValue &value, SDFMTMSelection mtm) {
  if (value.form == sdf::DelayValueForm::Triple) {
    if (mtm == SDFMTMSelection::Minimum)
      return value.min;
    if (mtm == SDFMTMSelection::Maximum)
      return value.max;
  }
  return value.typ;
}

static bool selectDelayValue(const ParsedIOPath::DelayValue &value,
                             SDFMTMSelection mtm, uint64_t sdfScaleFs,
                             uint64_t precisionFs,
                             const SDFScaleFactors &scaling,
                             std::optional<int64_t> &out) {
  const auto &selected = selectDecimal(value, scaling.source.value_or(mtm));
  out.reset();
  if (!selected)
    return true;
  auto corner = static_cast<unsigned>(mtm);
  assert(corner < scaling.byCorner.size() &&
         "SDF timing corner must be resolved");
  const auto &factor = scaling.byCorner[corner];
  out = factor ? roundDelay(multiplyDecimal(*selected, *factor), sdfScaleFs,
                            precisionFs)
               : roundDelay(*selected, sdfScaleFs, precisionFs);
  return out.has_value();
}

static bool isPulsePercent(const ExactDecimal &value) {
  int64_t order = addDecimalOrder(value.exponent10, value.significand.size());
  return !value.negative &&
         (order < 3 || (order == 3 && value.significand == "1"));
}

static std::string freezePulsePercent(const ExactDecimal &value) {
  int64_t order = addDecimalOrder(value.exponent10, value.significand.size());
  // Such a ratio of even the largest signed delay rounds to zero.
  if (order <= -18 || value.significand == "0")
    return "0e0";
  return (Twine(value.significand) + "e" + Twine(value.exponent10)).str();
}

static void retainInactiveSDFFields(
    SDFAnnotationDatabase::DelayFields &update, size_t fieldCount,
    llvm::function_ref<const ParsedIOPath::DelayValue *(size_t)> sourceField,
    SDFMTMSelection active, uint64_t scale, uint64_t precision,
    const SDFScaleFactors &scaling) {
  bool hasTriple = false;
  for (size_t slot = 0; slot != fieldCount; ++slot)
    if (const auto *value = sourceField(slot);
        value && value->form == sdf::DelayValueForm::Triple) {
      hasTriple = true;
      break;
    }
  if (!hasTriple && llvm::none_of(scaling.byCorner, [](const auto &factor) {
        return factor.has_value();
      }))
    return;
  std::array<std::optional<SDFAnnotationDatabase::DelayVector>, 2> rounded;
  bool distinct = false;
  for (unsigned corner = 0; corner != 3; ++corner) {
    if (corner == unsigned(active))
      continue;
    auto &bank = rounded[corner - unsigned(corner > unsigned(active))];
    bank.emplace();
    for (size_t slot = 0; slot != fieldCount; ++slot) {
      const auto *value = sourceField(slot);
      std::optional<int64_t> field;
      if (value && !selectDelayValue(*value, SDFMTMSelection(corner), scale,
                                     precision, scaling, field)) {
        bank.reset();
        break;
      }
      bank->push_back(field);
    }
    distinct |= !bank || !llvm::equal(*bank, update.delays);
  }
  if (!distinct)
    return;
  update.inactive =
      std::make_unique<SDFAnnotationDatabase::DelayFields::InactiveBanks>();
  for (auto [index, bank] : llvm::enumerate(rounded)) {
    if (!bank)
      continue;
    if (llvm::equal(*bank, update.delays))
      update.inactive->sameAsActive |= 1u << index;
    else
      update.inactive->banks[index].emplace(bank->begin(), bank->end());
  }
}

static void retainInactiveSDFFields(SDFAnnotationDatabase::DelayFields &update,
                                    ArrayRef<ParsedIOPath::DelayValue> values,
                                    SDFMTMSelection active, uint64_t scale,
                                    uint64_t precision,
                                    const SDFScaleFactors &scaling) {
  retainInactiveSDFFields(
      update, values.size(), [&](size_t slot) { return &values[slot]; }, active,
      scale, precision, scaling);
}

/// IEEE 1800-2023 Table 32-2: the SystemVerilog check kind, the argument slot
/// of its limit, and the SDF limit that feeds it.
struct TimingCheckTarget {
  slang::ast::SystemTimingCheckKind kind;
  unsigned slot;
  unsigned limit;
};

static SmallVector<TimingCheckTarget, 4>
timingCheckTargets(sdf::TimingCheckKind kind) {
  using SV = slang::ast::SystemTimingCheckKind;
  using SDF = sdf::TimingCheckKind;
  switch (kind) {
  case SDF::Setup:
    return {{SV::Setup, 2, 0}, {SV::SetupHold, 2, 0}};
  case SDF::Hold:
    return {{SV::Hold, 2, 0}, {SV::SetupHold, 3, 0}};
  case SDF::SetupHold:
    return {{SV::Setup, 2, 0},
            {SV::Hold, 2, 1},
            {SV::SetupHold, 2, 0},
            {SV::SetupHold, 3, 1}};
  case SDF::Recovery:
    return {{SV::Recovery, 2, 0}, {SV::RecRem, 2, 0}};
  case SDF::Removal:
    return {{SV::Removal, 2, 0}, {SV::RecRem, 3, 0}};
  case SDF::Recrem:
    return {{SV::Recovery, 2, 0},
            {SV::Removal, 2, 1},
            {SV::RecRem, 2, 0},
            {SV::RecRem, 3, 1}};
  case SDF::Skew:
    return {{SV::Skew, 2, 0}, {SV::TimeSkew, 2, 0}};
  case SDF::BidirectSkew:
    return {{SV::FullSkew, 2, 0}, {SV::FullSkew, 3, 1}};
  case SDF::Width:
    return {{SV::Width, 1, 0}};
  case SDF::Period:
    return {{SV::Period, 1, 0}};
  case SDF::NoChange:
    return {{SV::NoChange, 2, 0}, {SV::NoChange, 3, 1}};
  }
  return {};
}

/// The transition classes 01/0x/10/1x/x0/x1 of a SystemVerilog timing event,
/// with z as x (IEEE 1800-2023 31.5), or 0 when it names no edge.
static unsigned timingEventEdgeClasses(
    const slang::ast::SystemTimingCheckSymbol::Arg &arg) {
  if (arg.edgeDescriptors.empty()) {
    switch (arg.edge) {
    case slang::ast::EdgeKind::PosEdge:
      return 0x23;
    case slang::ast::EdgeKind::NegEdge:
      return 0x1c;
    case slang::ast::EdgeKind::BothEdges:
      return 0x3f;
    default:
      return 0;
    }
  }
  unsigned classes = 0;
  for (const auto &descriptor : arg.edgeDescriptors) {
    auto unknown = [](char value) {
      return value == 'x' || value == 'X' || value == 'z' || value == 'Z';
    };
    char from = descriptor[0], to = descriptor[1];
    if (from == '0')
      classes |= to == '1' ? 0x01 : unknown(to) ? 0x02 : 0;
    else if (from == '1')
      classes |= to == '0' ? 0x04 : unknown(to) ? 0x08 : 0;
    else if (unknown(from))
      classes |= to == '0' ? 0x10 : to == '1' ? 0x20 : 0;
  }
  return classes;
}

static unsigned sdfEdgeClasses(sdf::Edge edge) {
  switch (edge) {
  case sdf::Edge::Posedge:
    return 0x23;
  case sdf::Edge::Negedge:
    return 0x1c;
  case sdf::Edge::ZeroOne:
    return 0x01;
  case sdf::Edge::ZeroZ:
    return 0x02;
  case sdf::Edge::OneZero:
    return 0x04;
  case sdf::Edge::OneZ:
    return 0x08;
  case sdf::Edge::ZZero:
    return 0x10;
  case sdf::Edge::ZOne:
    return 0x20;
  case sdf::Edge::None:
    return 0;
  }
  return 0;
}

/// IEEE 1800-2023 32.4.2: an SDF event with no edge or condition places no
/// requirement on that terminal; one with an edge or a condition matches only
/// the same edge or condition on the SystemVerilog event.
static bool timingEventMatches(const slang::ast::SystemTimingCheckSymbol &check,
                               const slang::ast::SystemTimingCheckSymbol::Arg &arg,
                               const ParsedIOPath::Port &port, sdf::Edge edge,
                               const ParsedIOPath::Condition &condition) {
  if (!terminalMatches(check, arg.expr, port) ||
      !conditionMatches(check, arg.condition, condition))
    return false;
  return edge == sdf::Edge::None ||
         sdfEdgeClasses(edge) == timingEventEdgeClasses(arg);
}

/// IEEE 1800-2023 32.4.4: a port named by an INTERCONNECT is an instance path
/// relative to the annotation scope, ending in a port of the last instance.
static const slang::ast::PortSymbol *
resolveModulePort(const slang::ast::InstanceSymbol &scope, StringRef path,
                  char divider) {
  auto components = parseSDFPath(path, divider);
  if (components.empty())
    return nullptr;
  const slang::ast::InstanceSymbol *instance = &scope;
  for (const auto &[name, indices] : ArrayRef(components).drop_back()) {
    if (!indices.empty())
      return nullptr;
    const slang::ast::Symbol *child = instance->body.find(name);
    instance = child ? child->as_if<slang::ast::InstanceSymbol>() : nullptr;
    if (!instance)
      return nullptr;
  }
  const auto &[name, indices] = components.back();
  if (!indices.empty())
    return nullptr;
  const slang::ast::Symbol *port = instance->body.findPort(name);
  return port ? port->as_if<slang::ast::PortSymbol>() : nullptr;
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

class SDFMLIRImporter {
public:
  SDFMLIRImporter(StringRef sourceName, mlir::MLIRContext &context)
      : sourceName(sourceName), context(context), builder(&context) {}

  mlir::FailureOr<mlir::OwningOpRef<mlir::ModuleOp>>
  import(const SDFNode &root) {
    using namespace mlir;
    if (!formHead(root, "DELAYFILE")) {
      error(root, "SDF file must contain one DELAYFILE form");
      return failure();
    }

    SmallVector<NamedAttribute> headers;
    llvm::StringSet<> seenHeaders;
    headers.emplace_back(builder.getStringAttr("source"),
                         builder.getStringAttr(sourceName));
    StringAttr version;
    for (const SDFNode &entry : ArrayRef(root.children).drop_front()) {
      if (const SDFNode *form = formHead(entry, "SDFVERSION")) {
        if (!seenHeaders.insert("sdf_version").second) {
          error(entry, "duplicate singleton SDFVERSION header");
          continue;
        }
        if (form->children.size() != 2 ||
            form->children[1].kind != SDFNode::Kind::String) {
          error(entry, "malformed SDFVERSION header");
          continue;
        }
        version = builder.getStringAttr(form->children[1].text);
        continue;
      }
      if (parseHeader(entry, headers, seenHeaders))
        continue;
      if (!formHead(entry, "CELL") && !formHead(entry, "TIMINGENV"))
        error(entry, "unsupported or misplaced SDF DELAYFILE form");
    }
    if (!version) {
      error(root, "DELAYFILE requires an SDFVERSION header");
      return failure();
    }
    headers.emplace_back(builder.getStringAttr("sdf_version"), version);
    // Header names are singleton grammar productions in Clause 32.  Stop at
    // the normalized boundary before constructing an operation whenever a
    // malformed or duplicate header was diagnosed; MLIR must never receive a
    // duplicate attribute dictionary as a secondary parser mechanism.
    if (failedState)
      return failure();

    auto module = mlir::ModuleOp::create(location(root));
    builder.setInsertionPointToStart(module.getBody());
    Operation *delayFile = createRegionOp<sdf::SDFDelayFileOp>(root, headers);
    builder.setInsertionPointToStart(&delayFile->getRegion(0).front());
    for (const SDFNode &entry : ArrayRef(root.children).drop_front())
      if (formHead(entry, "CELL"))
        parseCell(entry);
    if (failedState)
      return failure();
    return mlir::OwningOpRef<mlir::ModuleOp>(module);
  }

private:
  mlir::Location location(const SDFNode &node) const {
    return mlir::FileLineColLoc::get(&context, sourceName, node.line,
                                     node.column);
  }

  void error(const SDFNode &node, const Twine &message) {
    mlir::emitError(location(node)) << message;
    failedState = true;
  }

  template <typename Op>
  mlir::Operation *createOp(const SDFNode &node,
                            ArrayRef<mlir::NamedAttribute> attributes) {
    mlir::OperationState state(location(node), Op::getOperationName());
    state.addAttributes(attributes);
    return builder.create(state);
  }

  template <typename Op>
  mlir::Operation *createRegionOp(const SDFNode &node,
                                  ArrayRef<mlir::NamedAttribute> attributes) {
    mlir::OperationState state(location(node), Op::getOperationName());
    state.addAttributes(attributes);
    mlir::Region *region = state.addRegion();
    region->push_back(new mlir::Block);
    return builder.create(state);
  }

  mlir::NamedAttribute named(StringRef name, mlir::Attribute value) {
    return {builder.getStringAttr(name), value};
  }

  template <typename Attr, typename... Args>
  Attr checked(const SDFNode &node, Args &&...arguments) {
    return Attr::getChecked(
        [&]() {
          failedState = true;
          return mlir::emitError(location(node));
        },
        &context, std::forward<Args>(arguments)...);
  }

  bool addHeader(const SDFNode &node, StringRef name, mlir::Attribute value,
                 SmallVectorImpl<mlir::NamedAttribute> &attributes,
                 llvm::StringSet<> &seenHeaders) {
    if (!seenHeaders.insert(name).second) {
      error(node, Twine("duplicate singleton ") + name + " header");
      return false;
    }
    attributes.push_back(named(name, value));
    return true;
  }

  bool parseHeader(const SDFNode &node,
                   SmallVectorImpl<mlir::NamedAttribute> &attributes,
                   llvm::StringSet<> &seenHeaders) {
    static constexpr StringLiteral stringHeaders[] = {
        "DESIGN", "DATE", "VENDOR", "PROGRAM", "VERSION", "PROCESS"};
    for (StringRef keywordName : stringHeaders) {
      const SDFNode *form = formHead(node, keywordName);
      if (!form)
        continue;
      if (form->children.size() != 2 ||
          (form->children[1].kind != SDFNode::Kind::String &&
           form->children[1].kind != SDFNode::Kind::Atom)) {
        error(node, Twine("malformed ") + keywordName + " header");
        return true;
      }
      std::string attrName =
          keywordName == "VERSION" ? "program_version" : keywordName.lower();
      addHeader(node, attrName, builder.getStringAttr(form->children[1].text),
                attributes, seenHeaders);
      return true;
    }
    if (const SDFNode *form = formHead(node, "DIVIDER")) {
      if (form->children.size() != 2 ||
          form->children[1].kind != SDFNode::Kind::Atom)
        error(node, "malformed DIVIDER header");
      else
        addHeader(node, "divider",
                  builder.getStringAttr(form->children[1].text), attributes,
                  seenHeaders);
      return true;
    }
    if (const SDFNode *form = formHead(node, "TIMESCALE")) {
      parseTimeScale(*form, attributes, seenHeaders);
      return true;
    }
    for (StringRef keywordName :
         {StringRef("VOLTAGE"), StringRef("TEMPERATURE")}) {
      if (const SDFNode *form = formHead(node, keywordName)) {
        if (form->children.size() != 2) {
          error(node, Twine("malformed ") + keywordName + " header");
          return true;
        }
        if (auto value = parseDelayValue(form->children[1]))
          addHeader(node, keywordName.lower(), value, attributes, seenHeaders);
        return true;
      }
    }
    return false;
  }

  void parseTimeScale(const SDFNode &form,
                      SmallVectorImpl<mlir::NamedAttribute> &attributes,
                      llvm::StringSet<> &seenHeaders) {
    if (form.children.size() != 2 && form.children.size() != 3) {
      error(form, "malformed TIMESCALE header");
      return;
    }
    std::string spelling = form.children[1].text;
    if (form.children.size() == 3)
      spelling += form.children[2].text;
    StringRef combined = spelling;
    size_t unitLength = combined.ends_with_insensitive("ms") ||
                                combined.ends_with_insensitive("us") ||
                                combined.ends_with_insensitive("ns") ||
                                combined.ends_with_insensitive("ps") ||
                                combined.ends_with_insensitive("fs")
                            ? 2
                            : 1;
    if (combined.size() <= unitLength) {
      error(form, "malformed exact TIMESCALE header");
      return;
    }
    auto amount = decimal(form, combined.drop_back(unitLength));
    auto unit = llvm::StringSwitch<std::optional<sdf::TimeUnit>>(
                    combined.take_back(unitLength).lower())
                    .Case("s", sdf::TimeUnit::Seconds)
                    .Case("ms", sdf::TimeUnit::Milliseconds)
                    .Case("us", sdf::TimeUnit::Microseconds)
                    .Case("ns", sdf::TimeUnit::Nanoseconds)
                    .Case("ps", sdf::TimeUnit::Picoseconds)
                    .Case("fs", sdf::TimeUnit::Femtoseconds)
                    .Default(std::nullopt);
    if (!amount || !unit) {
      error(form, "malformed exact TIMESCALE header");
      return;
    }
    auto timescale = checked<sdf::TimeScaleAttr>(form, amount, *unit);
    if (timescale)
      addHeader(form, "timescale", timescale, attributes, seenHeaders);
  }

  sdf::DecimalAttr decimal(const SDFNode &node, StringRef spelling) {
    auto result =
        checked<sdf::DecimalAttr>(node, builder.getStringAttr(spelling));
    return result;
  }

  sdf::DelayValueAttr parseDelayValue(const SDFNode &node) {
    if (node.kind != SDFNode::Kind::Atom &&
        (node.kind != SDFNode::Kind::List || node.children.size() > 1 ||
         (!node.children.empty() &&
          node.children.front().kind != SDFNode::Kind::Atom))) {
      error(node, "delay value must be a token or an empty or one-token list");
      return {};
    }
    if (node.kind == SDFNode::Kind::List && node.children.empty())
      return checked<sdf::DelayValueAttr>(
          node, sdf::DelayValueForm::Empty, sdf::DecimalAttr{},
          sdf::DecimalAttr{}, sdf::DecimalAttr{});
    StringRef token = node.kind == SDFNode::Kind::Atom
                          ? StringRef(node.text)
                          : StringRef(node.children.front().text);
    SmallVector<StringRef, 3> fields;
    token.split(fields, ':', /*MaxSplit=*/2, /*KeepEmpty=*/true);
    sdf::DecimalAttr min, typ, max;
    if (fields.size() == 1) {
      typ = decimal(node, fields[0]);
    } else if (fields.size() == 3) {
      if (!fields[0].empty())
        min = decimal(node, fields[0]);
      if (!fields[1].empty())
        typ = decimal(node, fields[1]);
      if (!fields[2].empty())
        max = decimal(node, fields[2]);
    } else {
      error(node, "delay value must be scalar or min:typ:max");
      return {};
    }
    return checked<sdf::DelayValueAttr>(node,
                                        fields.size() == 1
                                            ? sdf::DelayValueForm::Scalar
                                            : sdf::DelayValueForm::Triple,
                                        min, typ, max);
  }

  mlir::ArrayAttr parseDelayList(ArrayRef<SDFNode> nodes) {
    SmallVector<mlir::Attribute, 12> values;
    for (const SDFNode &node : nodes) {
      auto value = parseDelayValue(node);
      if (value)
        values.push_back(value);
    }
    return builder.getArrayAttr(values);
  }

  sdf::PortAttr parsePort(const SDFNode &node) {
    sdf::Edge edge = sdf::Edge::None;
    const SDFNode *nameNode = &node;
    if (node.kind == SDFNode::Kind::List && node.children.size() == 2) {
      auto parsedEdge = llvm::StringSwitch<std::optional<sdf::Edge>>(
                            StringRef(node.children[0].text).lower())
                            .Case("posedge", sdf::Edge::Posedge)
                            .Case("negedge", sdf::Edge::Negedge)
                            .Case("01", sdf::Edge::ZeroOne)
                            .Case("10", sdf::Edge::OneZero)
                            .Case("0z", sdf::Edge::ZeroZ)
                            .Case("z1", sdf::Edge::ZOne)
                            .Case("1z", sdf::Edge::OneZ)
                            .Case("z0", sdf::Edge::ZZero)
                            .Default(std::nullopt);
      if (!parsedEdge) {
        error(node, "unsupported edge identifier");
        return {};
      }
      edge = *parsedEdge;
      nameNode = &node.children[1];
    }
    if (nameNode->kind != SDFNode::Kind::Atom) {
      error(node, "port must be an identifier or edge-qualified identifier");
      return {};
    }
    StringRef spelling = nameNode->text;
    if (!spelling.starts_with("\\") &&
        spelling.find_first_of("!~&|^=") != StringRef::npos) {
      error(node, "port identifier cannot contain a condition operator");
      return {};
    }
    bool hasIndex = false;
    int64_t index = 0;
    size_t open = spelling.rfind('[');
    if (open != StringRef::npos && spelling.ends_with("]")) {
      StringRef indexText = spelling.slice(open + 1, spelling.size() - 1);
      if (indexText.empty() || indexText.getAsInteger(10, index)) {
        error(node, "port select requires a constant integer index");
        return {};
      }
      hasIndex = true;
      spelling = spelling.take_front(open);
    }
    return checked<sdf::PortAttr>(node, builder.getStringAttr(spelling),
                                  hasIndex, index, edge);
  }

  std::optional<sdf::ConditionOpcode> conditionOpcode(StringRef spelling) {
    return llvm::StringSwitch<std::optional<sdf::ConditionOpcode>>(
               spelling.lower())
        .Cases({"!", "~"}, sdf::ConditionOpcode::Not)
        .Cases({"&&", "&"}, sdf::ConditionOpcode::And)
        .Cases({"||", "|"}, sdf::ConditionOpcode::Or)
        .Case("^", sdf::ConditionOpcode::Xor)
        .Case("==", sdf::ConditionOpcode::Eq)
        .Case("!=", sdf::ConditionOpcode::Ne)
        .Case("===", sdf::ConditionOpcode::CaseEq)
        .Case("!==", sdf::ConditionOpcode::CaseNe)
        .Default(std::nullopt);
  }

  struct ConditionLexeme {
    enum class Kind { Operand, Operator } kind;
    StringRef spelling;
    sdf::ConditionOpcode opcode = sdf::ConditionOpcode::Port;
  };

  bool lexCompactCondition(const SDFNode &node,
                           SmallVectorImpl<ConditionLexeme> &lexemes) {
    StringRef spelling = node.text;
    // An escaped SDF identifier ends at token whitespace; operator glyphs in
    // that spelling are identifier data, not condition syntax.
    if (spelling.starts_with("\\")) {
      lexemes.push_back({ConditionLexeme::Kind::Operand, spelling,
                         sdf::ConditionOpcode::Port});
      return true;
    }
    size_t cursor = 0;
    auto operatorAt = [&](size_t at)
        -> std::optional<std::pair<sdf::ConditionOpcode, size_t>> {
      StringRef remaining = spelling.drop_front(at);
      for (auto candidate : {std::pair<StringLiteral, sdf::ConditionOpcode>{
                                 "!==", sdf::ConditionOpcode::CaseNe},
                             {"===", sdf::ConditionOpcode::CaseEq},
                             {"!=", sdf::ConditionOpcode::Ne},
                             {"==", sdf::ConditionOpcode::Eq},
                             {"&&", sdf::ConditionOpcode::And},
                             {"||", sdf::ConditionOpcode::Or},
                             {"!", sdf::ConditionOpcode::Not},
                             {"~", sdf::ConditionOpcode::Not},
                             {"&", sdf::ConditionOpcode::And},
                             {"|", sdf::ConditionOpcode::Or},
                             {"^", sdf::ConditionOpcode::Xor}})
        if (remaining.starts_with(candidate.first))
          return std::pair(candidate.second, candidate.first.size());
      return std::nullopt;
    };
    while (cursor < spelling.size()) {
      if (auto op = operatorAt(cursor)) {
        lexemes.push_back({ConditionLexeme::Kind::Operator,
                           spelling.slice(cursor, cursor + op->second),
                           op->first});
        cursor += op->second;
      } else {
        size_t begin = cursor;
        while (cursor < spelling.size() && !operatorAt(cursor))
          ++cursor;
        if (begin == cursor) {
          error(node, "condition contains an empty operand");
          return false;
        }
        lexemes.push_back({ConditionLexeme::Kind::Operand,
                           spelling.slice(begin, cursor),
                           sdf::ConditionOpcode::Port});
      }
      if (lexemes.size() > 4096) {
        error(node, "condition exceeds the supported token limit of 4096");
        return false;
      }
    }
    return !lexemes.empty();
  }

  bool appendConditionOperand(const SDFNode &node, StringRef spelling,
                              SmallVectorImpl<mlir::Attribute> &tokens) {
    std::string lowerStorage = spelling.lower();
    StringRef lower = lowerStorage;
    std::optional<int64_t> constant =
        llvm::StringSwitch<std::optional<int64_t>>(lower)
            .Cases({"0", "1'b0"}, 0)
            .Cases({"1", "1'b1"}, 1)
            .Cases({"x", "1'bx"}, 2)
            .Cases({"z", "1'bz"}, 3)
            .Default(std::nullopt);
    if (constant) {
      if (tokens.size() >= 4096) {
        error(node, "condition exceeds the supported token limit of 4096");
        return false;
      }
      auto token = checked<sdf::ConditionTokenAttr>(
          node, sdf::ConditionOpcode::Constant, sdf::PortAttr{},
          builder.getI64IntegerAttr(*constant));
      if (!token)
        return false;
      tokens.push_back(token);
      return true;
    }
    SDFNode operand = node;
    operand.text = spelling.str();
    auto port = parsePort(operand);
    if (!port)
      return false;
    if (tokens.size() >= 4096) {
      error(node, "condition exceeds the supported token limit of 4096");
      return false;
    }
    auto token = checked<sdf::ConditionTokenAttr>(
        node, sdf::ConditionOpcode::Port, port, mlir::IntegerAttr{});
    if (!token)
      return false;
    tokens.push_back(token);
    return true;
  }

  bool appendCompactCondition(const SDFNode &node,
                              SmallVectorImpl<mlir::Attribute> &tokens) {
    SmallVector<ConditionLexeme, 16> lexemes;
    if (!lexCompactCondition(node, lexemes))
      return false;
    size_t cursor = 0;
    auto appendOperator = [&](sdf::ConditionOpcode opcode) {
      if (tokens.size() >= 4096) {
        error(node, "condition exceeds the supported token limit of 4096");
        return false;
      }
      auto token = checked<sdf::ConditionTokenAttr>(
          node, opcode, sdf::PortAttr{}, mlir::IntegerAttr{});
      if (!token)
        return false;
      tokens.push_back(token);
      return true;
    };
    std::function<bool(unsigned)> parseExpression;
    auto precedence = [](sdf::ConditionOpcode opcode) -> unsigned {
      switch (opcode) {
      case sdf::ConditionOpcode::Or:
        return 1;
      case sdf::ConditionOpcode::Xor:
        return 2;
      case sdf::ConditionOpcode::And:
        return 3;
      case sdf::ConditionOpcode::Eq:
      case sdf::ConditionOpcode::Ne:
      case sdf::ConditionOpcode::CaseEq:
      case sdf::ConditionOpcode::CaseNe:
        return 4;
      default:
        return 0;
      }
    };
    std::function<bool()> parseUnary = [&]() {
      size_t notCount = 0;
      while (cursor < lexemes.size() &&
             lexemes[cursor].kind == ConditionLexeme::Kind::Operator &&
             lexemes[cursor].opcode == sdf::ConditionOpcode::Not) {
        ++cursor;
        ++notCount;
      }
      if (cursor >= lexemes.size() ||
          lexemes[cursor].kind != ConditionLexeme::Kind::Operand)
        return false;
      if (!appendConditionOperand(node, lexemes[cursor++].spelling, tokens))
        return false;
      while (notCount--)
        if (!appendOperator(sdf::ConditionOpcode::Not))
          return false;
      return true;
    };
    parseExpression = [&](unsigned minimumPrecedence) {
      if (!parseUnary())
        return false;
      while (cursor < lexemes.size() &&
             lexemes[cursor].kind == ConditionLexeme::Kind::Operator) {
        sdf::ConditionOpcode opcode = lexemes[cursor].opcode;
        unsigned currentPrecedence = precedence(opcode);
        if (currentPrecedence < minimumPrecedence || currentPrecedence == 0)
          break;
        ++cursor;
        if (!parseExpression(currentPrecedence + 1))
          return false;
        if (!appendOperator(opcode))
          return false;
      }
      return true;
    };
    if (!parseExpression(1) || cursor != lexemes.size()) {
      error(node, "condition has malformed compact operator syntax");
      return false;
    }
    return true;
  }

  bool appendCondition(const SDFNode &node,
                       SmallVectorImpl<mlir::Attribute> &tokens) {
    auto appendOperator = [&](sdf::ConditionOpcode opcode) {
      if (tokens.size() >= 4096) {
        error(node, "condition exceeds the supported token limit of 4096");
        return false;
      }
      auto token = checked<sdf::ConditionTokenAttr>(
          node, opcode, sdf::PortAttr{}, mlir::IntegerAttr{});
      if (!token)
        return false;
      tokens.push_back(token);
      return true;
    };
    if (node.kind == SDFNode::Kind::Atom) {
      return appendCompactCondition(node, tokens);
    }
    if (node.kind != SDFNode::Kind::List || node.children.empty()) {
      error(node, "condition contains an unsupported operand");
      return false;
    }
    if (node.children.size() == 1)
      return appendCondition(node.children.front(), tokens);
    if (node.children.size() == 2) {
      auto opcode = conditionOpcode(node.children[0].text);
      if (!opcode || *opcode != sdf::ConditionOpcode::Not ||
          !appendCondition(node.children[1], tokens)) {
        error(node, "condition requires a supported unary operator");
        return false;
      }
      return appendOperator(*opcode);
    }
    if (node.children.size() == 3) {
      auto prefix = conditionOpcode(node.children[0].text);
      auto infix = conditionOpcode(node.children[1].text);
      std::optional<sdf::ConditionOpcode> opcode = prefix ? prefix : infix;
      const SDFNode &left = prefix ? node.children[1] : node.children[0];
      const SDFNode &right = node.children[2];
      if (!opcode || *opcode == sdf::ConditionOpcode::Not ||
          !appendCondition(left, tokens) || !appendCondition(right, tokens)) {
        error(node, "condition requires a supported binary operator");
        return false;
      }
      return appendOperator(*opcode);
    }
    error(node, "condition expression exceeds the normalized operator arity");
    return false;
  }

  sdf::ConditionAttr parseCondition(const SDFNode &node) {
    SmallVector<mlir::Attribute, 16> tokens;
    if (!appendCondition(node, tokens) || tokens.size() > 4096)
      return {};
    return checked<sdf::ConditionAttr>(node, builder.getArrayAttr(tokens),
                                       false);
  }

  sdf::TimingEventAttr parseTimingEvent(const SDFNode &node) {
    sdf::ConditionAttr condition;
    const SDFNode *portNode = &node;
    if (node.kind == SDFNode::Kind::List && !node.children.empty() &&
        keyword(node.children.front(), "COND")) {
      // IEEE 1800-2023 32.4.2 writes (COND !mode (posedge clk)).
      if (node.children.size() != 3) {
        error(node, "conditional timing event requires exactly one expression "
                    "and port");
        return {};
      }
      condition = parseCondition(node.children[1]);
      portNode = &node.children[2];
    }
    auto port = parsePort(*portNode);
    return port ? checked<sdf::TimingEventAttr>(node, port, condition)
                : sdf::TimingEventAttr{};
  }

  void parseCell(const SDFNode &cell) {
    mlir::StringAttr cellType, instance;
    bool wildcard = false;
    for (const SDFNode &member : ArrayRef(cell.children).drop_front()) {
      if (const SDFNode *form = formHead(member, "CELLTYPE")) {
        if (form->children.size() == 2)
          cellType = builder.getStringAttr(form->children[1].text);
      } else if (const SDFNode *form = formHead(member, "INSTANCE")) {
        if (form->children.size() == 2 && form->children[1].text == "*")
          wildcard = true;
        else if (form->children.size() == 2)
          instance = builder.getStringAttr(form->children[1].text);
      }
    }
    if (!cellType) {
      error(cell, "CELL requires CELLTYPE");
      return;
    }
    SmallVector<mlir::NamedAttribute> attrs{named("cell_type", cellType)};
    if (instance)
      attrs.push_back(named("instance", instance));
    if (wildcard)
      attrs.push_back(named("wildcard", builder.getUnitAttr()));
    mlir::Operation *cellOp = createRegionOp<sdf::SDFCellOp>(cell, attrs);
    mlir::OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(&cellOp->getRegion(0).front());
    for (const SDFNode &member : ArrayRef(cell.children).drop_front()) {
      if (const SDFNode *delay = formHead(member, "DELAY"))
        parseDelaySection(*delay);
      else if (const SDFNode *timing = formHead(member, "TIMINGCHECK"))
        parseTimingChecks(*timing);
      else if (const SDFNode *labels = formHead(member, "LABEL"))
        parseLabels(*labels);
    }
  }

  void parseDelaySection(const SDFNode &section) {
    for (const SDFNode &modeNode : ArrayRef(section.children).drop_front()) {
      if (formHead(modeNode, "PATHPULSE")) {
        parsePulse(modeNode, sdf::PulseKind::Absolute);
        continue;
      }
      if (formHead(modeNode, "PATHPULSEPERCENT")) {
        parsePulse(modeNode, sdf::PulseKind::Percent);
        continue;
      }
      sdf::DelayMode mode;
      if (formHead(modeNode, "ABSOLUTE"))
        mode = sdf::DelayMode::Absolute;
      else if (formHead(modeNode, "INCREMENT"))
        mode = sdf::DelayMode::Increment;
      else {
        error(modeNode, "DELAY requires ABSOLUTE or INCREMENT records");
        continue;
      }
      for (const SDFNode &record : ArrayRef(modeNode.children).drop_front())
        parseDelayRecord(record, mode);
    }
  }

  void parseDelayRecord(const SDFNode &record, sdf::DelayMode mode) {
    if (formHead(record, "IOPATH"))
      return parsePath(record, mode, sdf::PathKind::IOPath, {});
    if (const SDFNode *form = formHead(record, "COND")) {
      if (form->children.size() != 3) {
        error(record, "COND requires exactly one expression and IOPATH");
        return;
      }
      const SDFNode &path = form->children.back();
      if (!formHead(path, "IOPATH")) {
        error(record, "COND must contain IOPATH");
        return;
      }
      auto condition = parseCondition(form->children[1]);
      return parsePath(path, mode, sdf::PathKind::Cond, condition);
    }
    if (const SDFNode *form = formHead(record, "CONDELSE")) {
      if (form->children.size() != 2 ||
          !formHead(form->children[1], "IOPATH")) {
        error(record, "CONDELSE must contain one IOPATH");
        return;
      }
      return parsePath(form->children[1], mode, sdf::PathKind::CondElse, {});
    }
    if (formHead(record, "INTERCONNECT"))
      return parseInterconnect(record, mode);
    if (formHead(record, "PORT"))
      return parseTerminal(record, mode, sdf::TerminalDelayKind::Port);
    if (formHead(record, "NETDELAY"))
      return parseTerminal(record, mode, sdf::TerminalDelayKind::NetDelay);
    if (formHead(record, "DEVICE"))
      return parseTerminal(record, mode, sdf::TerminalDelayKind::Device);
    if (formHead(record, "PATHPULSE"))
      return parsePulse(record, sdf::PulseKind::Absolute);
    if (formHead(record, "PATHPULSEPERCENT"))
      return parsePulse(record, sdf::PulseKind::Percent);
    error(record, "unsupported DELAY annotation record");
  }

  void parsePath(const SDFNode &record, sdf::DelayMode mode, sdf::PathKind kind,
                 sdf::ConditionAttr condition) {
    if (record.children.size() < 4) {
      error(record, "IOPATH requires input, output, and delay values");
      return;
    }
    auto input = parsePort(record.children[1]);
    auto output = parsePort(record.children[2]);
    auto values = ArrayRef(record.children).drop_front(3);
    SmallVector<mlir::Attribute, 12> delays, reject, errorLimits;
    SmallVector<bool, 12> explicitFields;
    auto empty = sdf::DelayValueAttr::get(
        builder.getContext(), sdf::DelayValueForm::Empty, {}, {}, {});
    for (const auto &value : values) {
      auto group = ArrayRef(value.children);
      bool nested = value.kind == SDFNode::Kind::List && !group.empty() &&
                    group.front().kind == SDFNode::Kind::List;
      if (nested && (group.size() < 2 || group.size() > 3)) {
        error(
            value,
            "nested IOPATH value expects a delay and one or two pulse limits");
        return;
      }
      auto delay = parseDelayValue(nested ? group.front() : value);
      bool explicitField = nested;
      auto r = explicitField ? parseDelayValue(group[1]) : empty;
      auto e =
          explicitField && group.size() == 3 ? parseDelayValue(group[2]) : r;
      if (!delay || !r || !e)
        return;
      delays.push_back(delay);
      reject.push_back(r);
      errorLimits.push_back(e);
      explicitFields.push_back(explicitField);
    }
    SmallVector<mlir::NamedAttribute> attrs{
        named("mode", builder.getI32IntegerAttr(static_cast<int32_t>(mode))),
        named("kind", builder.getI32IntegerAttr(static_cast<int32_t>(kind))),
        named("input", input), named("output", output),
        named("delays", builder.getArrayAttr(delays))};
    if (llvm::is_contained(explicitFields, true)) {
      attrs.push_back(
          named("pulse_fields", builder.getDenseBoolArrayAttr(explicitFields)));
      attrs.push_back(named("reject_limits", builder.getArrayAttr(reject)));
      attrs.push_back(named("error_limits", builder.getArrayAttr(errorLimits)));
    }
    if (condition)
      attrs.push_back(named("condition", condition));
    createOp<sdf::SDFPathDelayOp>(record, attrs);
  }

  void parseInterconnect(const SDFNode &record, sdf::DelayMode mode) {
    if (record.children.size() < 4) {
      error(record, "INTERCONNECT requires two ports and delay values");
      return;
    }
    createOp<sdf::SDFInterconnectDelayOp>(
        record,
        {named("mode", builder.getI32IntegerAttr(static_cast<int32_t>(mode))),
         named("source_port", parsePort(record.children[1])),
         named("destination_port", parsePort(record.children[2])),
         named("delays",
               parseDelayList(ArrayRef(record.children).drop_front(3)))});
  }

  void parseTerminal(const SDFNode &record, sdf::DelayMode mode,
                     sdf::TerminalDelayKind kind) {
    size_t delayStart = 1;
    sdf::PortAttr terminal;
    if (kind != sdf::TerminalDelayKind::Device ||
        (record.children.size() > 1 &&
         record.children[1].kind != SDFNode::Kind::List)) {
      if (record.children.size() < 3) {
        error(record, "terminal delay requires a terminal and delay values");
        return;
      }
      terminal = parsePort(record.children[1]);
      delayStart = 2;
    }
    SmallVector<mlir::NamedAttribute> attrs{
        named("mode", builder.getI32IntegerAttr(static_cast<int32_t>(mode))),
        named("kind", builder.getI32IntegerAttr(static_cast<int32_t>(kind))),
        named("delays", parseDelayList(
                            ArrayRef(record.children).drop_front(delayStart)))};
    if (terminal)
      attrs.push_back(named("terminal", terminal));
    createOp<sdf::SDFTerminalDelayOp>(record, attrs);
  }

  void parsePulse(const SDFNode &record, sdf::PulseKind kind) {
    size_t cursor = 1;
    sdf::PortAttr input, output;
    if (record.children.size() >= 4) {
      input = parsePort(record.children[cursor++]);
      output = parsePort(record.children[cursor++]);
    }
    size_t count = record.children.size() - cursor;
    if (count != 1 && count != 2) {
      error(record, "pulse record requires one or two limits");
      return;
    }
    auto reject = parseDelayValue(record.children[cursor]);
    auto errorLimit =
        count == 2 ? parseDelayValue(record.children[cursor + 1]) : reject;
    SmallVector<mlir::NamedAttribute> attrs{
        named("kind", builder.getI32IntegerAttr(static_cast<int32_t>(kind))),
        named("reject", reject), named("error", errorLimit)};
    if (input) {
      attrs.push_back(named("input", input));
      attrs.push_back(named("output", output));
    }
    createOp<sdf::SDFPulseOp>(record, attrs);
  }

  void parseTimingChecks(const SDFNode &section) {
    for (const SDFNode &record : ArrayRef(section.children).drop_front()) {
      auto kind = llvm::StringSwitch<std::optional<sdf::TimingCheckKind>>(
                      record.children.empty()
                          ? StringRef{}
                          : StringRef(record.children.front().text).lower())
                      .Case("setup", sdf::TimingCheckKind::Setup)
                      .Case("hold", sdf::TimingCheckKind::Hold)
                      .Case("setuphold", sdf::TimingCheckKind::SetupHold)
                      .Case("recovery", sdf::TimingCheckKind::Recovery)
                      .Case("removal", sdf::TimingCheckKind::Removal)
                      .Case("recrem", sdf::TimingCheckKind::Recrem)
                      .Case("skew", sdf::TimingCheckKind::Skew)
                      .Case("bidirectskew", sdf::TimingCheckKind::BidirectSkew)
                      .Case("period", sdf::TimingCheckKind::Period)
                      .Case("width", sdf::TimingCheckKind::Width)
                      .Case("nochange", sdf::TimingCheckKind::NoChange)
                      .Default(std::nullopt);
      if (!kind) {
        error(record, "unsupported TIMINGCHECK record");
        continue;
      }
      size_t eventCount = (*kind == sdf::TimingCheckKind::Period ||
                           *kind == sdf::TimingCheckKind::Width)
                              ? 1
                              : 2;
      size_t limitCount = (*kind == sdf::TimingCheckKind::SetupHold ||
                           *kind == sdf::TimingCheckKind::Recrem ||
                           *kind == sdf::TimingCheckKind::BidirectSkew ||
                           *kind == sdf::TimingCheckKind::NoChange)
                              ? 2
                              : 1;
      size_t required = 1 + eventCount + limitCount;
      bool wrongArity = record.children.size() < required;
      // SDF gives a combined check optional (SCOND condition) and
      // (CCOND condition) records, for the timestamp and timecheck conditions.
      sdf::ConditionAttr timestamp, timecheck;
      bool combined = *kind == sdf::TimingCheckKind::SetupHold ||
                      *kind == sdf::TimingCheckKind::Recrem;
      if (!wrongArity)
        for (const SDFNode &extra :
             ArrayRef(record.children).drop_front(required)) {
          const SDFNode *stamp = formHead(extra, "SCOND");
          const SDFNode *check = formHead(extra, "CCOND");
          if (!combined || (!stamp && !check) || extra.children.size() != 2) {
            wrongArity = true;
            break;
          }
          (stamp ? timestamp : timecheck) = parseCondition(extra.children[1]);
        }
      if (wrongArity) {
        error(record, "timing-check record has the wrong arity");
        continue;
      }
      SmallVector<mlir::Attribute> events, limits;
      for (size_t i = 0; i < eventCount; ++i)
        if (auto event = parseTimingEvent(record.children[1 + i]))
          events.push_back(event);
      for (size_t i = 0; i < limitCount; ++i)
        if (auto limit = parseDelayValue(record.children[1 + eventCount + i]))
          limits.push_back(limit);
      SmallVector<mlir::NamedAttribute> attrs{
          named("kind",
                builder.getI32IntegerAttr(static_cast<int32_t>(*kind))),
          named("events", builder.getArrayAttr(events)),
          named("limits", builder.getArrayAttr(limits))};
      if (timestamp)
        attrs.push_back(named("timestamp_condition", timestamp));
      if (timecheck)
        attrs.push_back(named("timecheck_condition", timecheck));
      createOp<sdf::SDFTimingCheckOp>(record, attrs);
    }
  }

  void parseLabels(const SDFNode &section) {
    for (const SDFNode &modeNode : ArrayRef(section.children).drop_front()) {
      sdf::DelayMode mode;
      if (formHead(modeNode, "ABSOLUTE"))
        mode = sdf::DelayMode::Absolute;
      else if (formHead(modeNode, "INCREMENT"))
        mode = sdf::DelayMode::Increment;
      else {
        // IEEE 1800-2017 32.4.3: LABEL changes specparams using the SDF
        // ABSOLUTE/INCREMENT grouping. Keep the mode explicit in transient IR
        // so ordered application never has to reconstruct source structure.
        error(modeNode, "LABEL requires ABSOLUTE or INCREMENT records");
        continue;
      }
      for (const SDFNode &record : ArrayRef(modeNode.children).drop_front()) {
        if (record.kind != SDFNode::Kind::List || record.children.size() != 2 ||
            record.children.front().kind != SDFNode::Kind::Atom) {
          error(record, "LABEL entry requires a name and value");
          continue;
        }
        createOp<sdf::SDFLabelOp>(
            record,
            {named("mode",
                   builder.getI32IntegerAttr(static_cast<int32_t>(mode))),
             named("name", builder.getStringAttr(record.children[0].text)),
             named("value", parseDelayValue(record.children[1]))});
      }
    }
  }

  StringRef sourceName;
  mlir::MLIRContext &context;
  mlir::OpBuilder builder;
  bool failedState = false;
};

} // namespace

mlir::FailureOr<mlir::OwningOpRef<mlir::ModuleOp>>
importSDF(StringRef sourceName, StringRef contents, mlir::MLIRContext &context,
          bool verifyIR, uint64_t maxInputBytes) {
  context.getOrLoadDialect<sdf::TalosSDFDialect>();
  std::optional<SDFNode> root =
      SDFParser(sourceName, contents, maxInputBytes).parse();
  if (!root)
    return mlir::failure();
  auto module = SDFMLIRImporter(sourceName, context).import(*root);
  if (mlir::failed(module))
    return mlir::failure();
  if (verifyIR && mlir::failed(mlir::verify(**module)))
    return mlir::failure();
  return module;
}

namespace {

static std::pair<unsigned, unsigned>
sourcePosition(mlir::Operation *operation) {
  if (auto location = dyn_cast<mlir::FileLineColLoc>(operation->getLoc()))
    return {location.getLine(), location.getColumn()};
  return {1, 1};
}

static void sdfIRDiagnostic(sdf::SDFDelayFileOp file,
                            mlir::Operation *operation, const Twine &message) {
  auto [line, column] = sourcePosition(operation);
  errs() << file.getSource() << ':' << line << ':' << column
         << ": error: " << message << '\n';
}

static std::optional<ParsedSDF> consumeSDFIR(mlir::ModuleOp module) {
  auto files = module.getOps<sdf::SDFDelayFileOp>();
  if (!llvm::hasSingleElement(files))
    return std::nullopt;
  sdf::SDFDelayFileOp file = *files.begin();
  ParsedSDF result;
  if (auto divider = file.getDividerAttr())
    result.divider = divider.getValue().front();
  auto timescale = file.getTimescaleAttr();
  if (!timescale) {
    sdfIRDiagnostic(file, file, "static SDF annotation requires TIMESCALE");
    return std::nullopt;
  }
  auto amount = parseDecimal(timescale.getAmount().getSpelling().getValue());
  if (!amount || amount->negative) {
    sdfIRDiagnostic(file, file, "invalid SDF TIMESCALE amount");
    return std::nullopt;
  }
  uint64_t unit = 1;
  switch (timescale.getUnit()) {
  case sdf::TimeUnit::Seconds:
    unit = UINT64_C(1'000'000'000'000'000);
    break;
  case sdf::TimeUnit::Milliseconds:
    unit = UINT64_C(1'000'000'000'000);
    break;
  case sdf::TimeUnit::Microseconds:
    unit = UINT64_C(1'000'000'000);
    break;
  case sdf::TimeUnit::Nanoseconds:
    unit = UINT64_C(1'000'000);
    break;
  case sdf::TimeUnit::Picoseconds:
    unit = UINT64_C(1'000);
    break;
  case sdf::TimeUnit::Femtoseconds:
    break;
  }
  std::optional<unsigned> unitOrder = powerOfTenOrder(unit);
  if (!unitOrder) {
    sdfIRDiagnostic(file, file, "unsupported SDF TIMESCALE unit");
    return std::nullopt;
  }
  int64_t timeScaleOrder =
      addDecimalOrder(amount->exponent10, static_cast<int>(*unitOrder));
  std::optional<uint64_t> scaled = scaleDecimalExactlyToLimit(
      *amount, timeScaleOrder, std::numeric_limits<uint64_t>::max());
  if (!scaled || !*scaled) {
    sdfIRDiagnostic(file, file,
                    "SDF TIMESCALE is incompatible with static annotation");
    return std::nullopt;
  }
  result.timeScaleFs = *scaled;

  for (sdf::SDFCellOp cellOp :
       file.getBody().front().getOps<sdf::SDFCellOp>()) {
    ParsedCell cell;
    std::tie(cell.line, cell.column) = sourcePosition(cellOp);
    cell.cellType = cellOp.getCellType().str();
    if (auto instance = cellOp.getInstanceAttr())
      cell.instance = instance.getValue().str();
    cell.wildcard = static_cast<bool>(cellOp.getWildcardAttr());
    for (mlir::Operation &operation : cellOp.getBody().front()) {
      auto convertValue = [&](mlir::Operation *at, sdf::DelayValueAttr value,
                              bool allowNegative,
                              StringRef negativeDiagnostic =
                                  "invalid SDF delay value")
          -> std::optional<ParsedIOPath::DelayValue> {
        ParsedIOPath::DelayValue parsed;
        parsed.form = value.getForm();
        auto member = [&](sdf::DecimalAttr attr,
                          std::optional<ExactDecimal> &destination) {
          if (!attr)
            return true;
          destination = parseDecimal(attr.getSpelling().getValue());
          if (!destination || (!allowNegative && destination->negative)) {
            sdfIRDiagnostic(file, at,
                            destination ? negativeDiagnostic
                                        : "invalid SDF delay value");
            return false;
          }
          return true;
        };
        if (!member(value.getMin(), parsed.min) ||
            !member(value.getTyp(), parsed.typ) ||
            !member(value.getMax(), parsed.max))
          return std::nullopt;
        return parsed;
      };
      auto copyPortAttr = [](sdf::PortAttr port) {
        ParsedIOPath::Port result{port.getName().getValue().str(),
                                  std::nullopt};
        if (port.getHasIndex())
          result.index = static_cast<int32_t>(port.getIndex());
        return result;
      };
      auto copyCondition = [&](sdf::ConditionAttr condition) {
        ParsedIOPath::Condition result;
        if (!condition)
          return result;
        for (mlir::Attribute attribute : condition.getTokens()) {
          auto token = cast<sdf::ConditionTokenAttr>(attribute);
          ParsedIOPath::ConditionToken copy;
          copy.opcode = token.getOpcode();
          if (token.getPort())
            copy.port = copyPortAttr(token.getPort());
          if (token.getConstant())
            copy.constant = token.getConstant().getInt();
          result.push_back(std::move(copy));
        }
        return result;
      };
      if (auto check = dyn_cast<sdf::SDFTimingCheckOp>(operation)) {
        ParsedTimingCheck parsed;
        std::tie(parsed.line, parsed.column) = sourcePosition(check);
        parsed.kind = check.getKind();
        for (mlir::Attribute attribute : check.getEvents()) {
          auto event = cast<sdf::TimingEventAttr>(attribute);
          parsed.events.push_back(copyPortAttr(event.getPort()));
          parsed.edges.push_back(event.getPort().getEdge());
          parsed.conditions.push_back(copyCondition(event.getCondition()));
        }
        parsed.timestampCondition =
            copyCondition(check.getTimestampConditionAttr());
        parsed.timecheckCondition =
            copyCondition(check.getTimecheckConditionAttr());
        for (mlir::Attribute attribute : check.getLimits()) {
          std::optional<ParsedIOPath::DelayValue> value =
              convertValue(check, cast<sdf::DelayValueAttr>(attribute),
                           /*allowNegative=*/true);
          if (!value)
            return std::nullopt;
          parsed.limits.push_back(std::move(*value));
        }
        cell.timingChecks.push_back(std::move(parsed));
        continue;
      }
      if (auto label = dyn_cast<sdf::SDFLabelOp>(operation)) {
        ParsedLabel parsed;
        std::tie(parsed.line, parsed.column) = sourcePosition(label);
        parsed.name = label.getName().str();
        parsed.kind =
            label.getMode() == sdf::DelayMode::Increment
                ? SDFAnnotationDatabase::DelayAnnotation::Kind::Increment
                : SDFAnnotationDatabase::DelayAnnotation::Kind::Absolute;
        std::optional<ParsedIOPath::DelayValue> value = convertValue(
            label, label.getValue(),
            parsed.kind ==
                SDFAnnotationDatabase::DelayAnnotation::Kind::Increment);
        if (!value)
          return std::nullopt;
        parsed.value = std::move(*value);
        cell.labels.push_back(std::move(parsed));
        continue;
      }
      if (auto pulse = dyn_cast<sdf::SDFPulseOp>(operation)) {
        ParsedPulse parsed;
        std::tie(parsed.line, parsed.column) = sourcePosition(pulse);
        parsed.percent = pulse.getKind() == sdf::PulseKind::Percent;
        if (pulse.getInput())
          parsed.input = copyPortAttr(*pulse.getInput());
        if (pulse.getOutput())
          parsed.output = copyPortAttr(*pulse.getOutput());
        std::optional<ParsedIOPath::DelayValue> reject =
            convertValue(pulse, pulse.getReject(), false);
        std::optional<ParsedIOPath::DelayValue> error =
            convertValue(pulse, pulse.getError(), false);
        if (!reject || !error)
          return std::nullopt;
        if (parsed.percent)
          for (const auto *limits : {&*reject, &*error})
            for (const auto *field : {&limits->min, &limits->typ, &limits->max})
              if (*field && !isPulsePercent(**field)) {
                sdfIRDiagnostic(file, pulse,
                                "SDF pulse percentage is outside 0–100");
                return std::nullopt;
              }
        parsed.reject = std::move(*reject);
        parsed.error = std::move(*error);
        cell.pulses.push_back(std::move(parsed));
        continue;
      }
      auto interconnect = dyn_cast<sdf::SDFInterconnectDelayOp>(operation);
      auto terminal = dyn_cast<sdf::SDFTerminalDelayOp>(operation);
      if (interconnect ||
          // IEEE 1800-2023 Table 32-3 annotates PORT and NETDELAY alike.
          (terminal &&
           (terminal.getKind() == sdf::TerminalDelayKind::Port ||
            terminal.getKind() == sdf::TerminalDelayKind::NetDelay) &&
           terminal.getTerminal())) {
        ParsedInterconnect parsed;
        std::tie(parsed.line, parsed.column) = sourcePosition(&operation);
        sdf::DelayMode mode =
            interconnect ? interconnect.getMode() : terminal.getMode();
        parsed.kind = mode == sdf::DelayMode::Increment
                          ? SDFAnnotationDatabase::DelayAnnotation::Kind::
                                Increment
                          : SDFAnnotationDatabase::DelayAnnotation::Kind::
                                Absolute;
        if (interconnect) {
          parsed.source = copyPortAttr(interconnect.getSourcePort());
          parsed.load = copyPortAttr(interconnect.getDestinationPort());
        } else {
          parsed.load = copyPortAttr(*terminal.getTerminal());
        }
        mlir::ArrayAttr delays =
            interconnect ? interconnect.getDelays() : terminal.getDelays();
        // IEEE 1800-2023 32.4.4 gives an interconnect twelve transition
        // delays; the net-delay form carries rise, fall, and turn-off.
        bool supported = delays.size() <= 3;
        for (mlir::Attribute attribute : delays) {
          std::optional<ParsedIOPath::DelayValue> value =
              convertValue(&operation, cast<sdf::DelayValueAttr>(attribute),
                           parsed.kind == SDFAnnotationDatabase::
                                              DelayAnnotation::Kind::Increment);
          if (!value)
            return std::nullopt;
          parsed.delays.push_back(std::move(*value));
        }
        if (supported)
          cell.interconnects.push_back(std::move(parsed));
        else
          cell.unsupportedTimingData.push_back(
              {"interconnect delay with more than three values", parsed.line,
               parsed.column});
        continue;
      }
      auto pathOp = dyn_cast<sdf::SDFPathDelayOp>(operation);
      bool device =
          terminal && terminal.getKind() == sdf::TerminalDelayKind::Device;
      if (!pathOp && !device) {
        auto [line, column] = sourcePosition(&operation);
        StringRef description = isa<sdf::SDFTimingCheckOp>(operation)
                                    ? "TIMINGCHECK"
                                    : operation.getName().getStringRef();
        cell.unsupportedTimingData.push_back({description.str(), line, column});
        continue;
      }
      ParsedIOPath path;
      std::tie(path.line, path.column) = sourcePosition(&operation);
      sdf::DelayMode pathMode = pathOp ? pathOp.getMode() : terminal.getMode();
      path.kind = pathMode == sdf::DelayMode::Increment
                      ? SDFAnnotationDatabase::DelayAnnotation::Kind::Increment
                      : SDFAnnotationDatabase::DelayAnnotation::Kind::Absolute;
      if (pathOp) {
        path.condition = copyCondition(pathOp.getConditionAttr());
        path.condElse = pathOp.getKind() == sdf::PathKind::CondElse;
        path.input = copyPortAttr(pathOp.getInput());
        path.output = copyPortAttr(pathOp.getOutput());
        if (pathOp.getInput().getEdge() == sdf::Edge::Posedge)
          path.edge = slang::ast::EdgeKind::PosEdge;
        else if (pathOp.getInput().getEdge() == sdf::Edge::Negedge)
          path.edge = slang::ast::EdgeKind::NegEdge;
      } else {
        path.device = true;
        if (terminal.getTerminal())
          path.output = copyPortAttr(*terminal.getTerminal());
      }
      bool increment =
          path.kind == SDFAnnotationDatabase::DelayAnnotation::Kind::Increment;
      auto copyDelays = [&](mlir::ArrayAttr values, auto &destination) {
        for (auto value : values.getAsRange<sdf::DelayValueAttr>()) {
          auto parsed = convertValue(&operation, value, increment,
                                     "invalid nonnegative SDF delay value");
          if (!parsed)
            return false;
          destination.push_back(std::move(*parsed));
        }
        return true;
      };
      if (!copyDelays(pathOp ? pathOp.getDelays() : terminal.getDelays(),
                      path.delays))
        return std::nullopt;
      if (pathOp && pathOp.getPulseFieldsAttr()) {
        for (auto [index, explicitField] :
             llvm::enumerate(pathOp.getPulseFieldsAttr().asArrayRef()))
          if (explicitField)
            path.pulseFields |= 1u << index;
        if (!copyDelays(pathOp.getRejectLimitsAttr(), path.rejectLimits) ||
            !copyDelays(pathOp.getErrorLimitsAttr(), path.errorLimits))
          return std::nullopt;
      }
      cell.paths.push_back(std::move(path));
    }
    result.cells.push_back(std::move(cell));
  }
  return result;
}

} // namespace

const SDFAnnotationDatabase::DelayAnnotations *
SDFAnnotationDatabase::getTimingPathAnnotations(
    const slang::ast::TimingPathSymbol &path) const {
  auto found = timingPathAnnotations.find(&path);
  return found == timingPathAnnotations.end() ? nullptr : &found->second;
}

const SDFAnnotationDatabase::DelayAnnotations *
SDFAnnotationDatabase::getTimingCheckAnnotations(
    const slang::ast::SystemTimingCheckSymbol &check) const {
  auto found = timingCheckAnnotations.find(&check);
  return found == timingCheckAnnotations.end() ? nullptr : &found->second;
}

const SDFAnnotationDatabase::DelayAnnotations *
SDFAnnotationDatabase::getSpecparamAnnotations(
    const slang::ast::SpecparamSymbol &specparam) const {
  auto found = specparamAnnotations.find(&specparam);
  return found == specparamAnnotations.end() ? nullptr : &found->second;
}

const SDFAnnotationDatabase::DelayAnnotations *
SDFAnnotationDatabase::getPathPulseAnnotations(
    const slang::ast::TimingPathSymbol &path) const {
  auto found = pathPulseAnnotations.find(&path);
  return found == pathPulseAnnotations.end() ? nullptr : &found->second;
}

const SDFAnnotationDatabase::DelayAnnotations *
SDFAnnotationDatabase::getInterconnectAnnotations(
    const slang::ast::Symbol &portNet) const {
  auto found = interconnectAnnotations.find(&portNet);
  return found == interconnectAnnotations.end() ? nullptr : &found->second;
}

const SDFAnnotationDatabase::AnnotationLog *
SDFAnnotationDatabase::getLog(const slang::ast::CallExpression &call) const {
  auto found = logs.find(&call);
  return found == logs.end() ? nullptr : &found->second;
}

bool SDFAnnotationDatabase::isAppliedCall(
    const slang::ast::CallExpression &call) const {
  return appliedCalls.contains(&call);
}

std::unique_ptr<SDFAnnotationDatabase>
buildSDFAnnotationDatabase(slang::ast::Compilation &compilation,
                           const slang::SourceManager &sourceManager,
                           const SDFResourceLimits &limits,
                           bool collectTimingCorners) {
  auto result = std::make_unique<SDFAnnotationDatabase>();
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

  struct OrderedCandidate {
    const slang::ast::CallExpression *call;
    const slang::ast::InstanceSymbol *scope;
    const slang::ast::ProceduralBlockSymbol *block;
  };
  SmallVector<OrderedCandidate, 2> orderedCandidates;
  for (const DesignInventory::AnnotationCall &candidate : inventory.calls) {
    auto startup = inventory.startupBlock.find(candidate.call);
    if (startup == inventory.startupBlock.end())
      continue;
    if (const slang::ast::InstanceSymbol *scope =
            annotationScope(*candidate.call, inventory, candidate.owner))
      orderedCandidates.push_back({candidate.call, scope, startup->second});
  }
  const uint64_t maxAnnotationApplicationWork = limits.maxApplicationWork;
  size_t annotationApplicationWork = 0;
  DenseSet<const slang::ast::CallExpression *> unorderedCalls;
  auto contains = [](StringRef outer, StringRef inner) {
    return inner == outer || (inner.starts_with(outer) &&
                              inner.drop_front(outer.size()).starts_with("."));
  };
  for (auto [leftIndex, left] : llvm::enumerate(orderedCandidates)) {
    for (const OrderedCandidate &right :
         ArrayRef(orderedCandidates).drop_front(leftIndex + 1)) {
      if (annotationApplicationWork == maxAnnotationApplicationWork) {
        callDiagnostic(sourceManager, *right.call, "error",
                       "static SDF annotation application-work resource "
                       "limit exceeded");
        return nullptr;
      }
      ++annotationApplicationWork;
      if (left.block == right.block)
        continue;
      std::string leftPath = left.scope->getHierarchicalPath();
      std::string rightPath = right.scope->getHierarchicalPath();
      if (!contains(leftPath, rightPath) && !contains(rightPath, leftPath))
        continue;
      // IEEE 1800-2017 32.5/.6 make successive annotations observable. Calls
      // in different initial processes have no language order; reject only
      // overlapping annotation roots, while proving disjoint roots commute.
      unorderedCalls.insert(left.call);
      unorderedCalls.insert(right.call);
    }
  }
  DenseMap<const slang::ast::InstanceSymbol *,
           SmallVector<const slang::ast::TimingPathSymbol *, 4>>
      pathCache;
  DenseMap<const slang::ast::InstanceSymbol *, SpecifyInventory> specifyCache;
  struct CachedSDF {
    std::shared_ptr<const std::string> filename;
    std::shared_ptr<const ParsedSDF> contents;
  };
  StringMap<CachedSDF> parsedSDFCache;
  const uint64_t maxStaticSDFFileBytes = limits.maxFileBytes;
  const uint64_t maxStaticSDFCacheBytes = limits.maxCacheBytes;
  const uint64_t maxStaticSDFCacheFiles = limits.maxCacheFiles;
  const uint64_t maxStaticSDFCacheEntries = limits.maxCacheEntries;
  const uint64_t maxMatchedDelayUpdates = limits.maxMatchedUpdates;
  size_t parsedSDFCacheBytes = 0;
  size_t parsedSDFCacheEntries = 0;
  size_t matchedDelayUpdates = 0;
  bool invalid = false;
  mlir::MLIRContext sdfContext;

  SmallVector<DesignInventory::AnnotationCall, 2> annotationCalls;
  for (const slang::ast::CallExpression *call : inventory.orderedStartupCalls) {
    auto owner = inventory.callOwner.find(call);
    if (owner != inventory.callOwner.end())
      annotationCalls.push_back({call, owner->second});
  }
  for (const DesignInventory::AnnotationCall &call : inventory.calls)
    if (!inventory.startupCalls.contains(call.call))
      annotationCalls.push_back(call);

  // IEEE 1800-2017 32.5/.6: successive annotations are not commutative.
  // The startup scanner records sequential-block statement order directly;
  // calls in distinct overlapping initial processes were rejected above and
  // calls in disjoint roots commute, so this is the total observable order.
  for (auto [fileOrder, annotationCall] : llvm::enumerate(annotationCalls)) {
    const slang::ast::CallExpression *call = annotationCall.call;
    // IEEE 1800-2017 32.9 defines `$sdf_annotate` as an executing system
    // task. Baking it into the elaborated timing metadata is equivalent only
    // when execution is provably once, at startup, and in source order.
    if (!inventory.startupCalls.contains(call) ||
        unorderedCalls.contains(call)) {
      callDiagnostic(sourceManager, *call, "error",
                     unorderedCalls.contains(call)
                         ? "static $sdf_annotate cannot order calls across "
                           "multiple initial blocks with overlapping scopes"
                         : "static $sdf_annotate must be an unconditional, "
                           "undelayed statement in one initial block");
      invalid = true;
      continue;
    }
    if (call->arguments().size() > 7) {
      callDiagnostic(sourceManager, *call, "error",
                     "$sdf_annotate accepts at most seven arguments");
      invalid = true;
      continue;
    }
    std::optional<std::string> filename = constantFilename(*call, inventory);
    const slang::ast::InstanceSymbol *scope =
        annotationScope(*call, inventory, annotationCall.owner);
    if (!filename || !scope) {
      callDiagnostic(sourceManager, *call, "error",
                     "$sdf_annotate requires a constant string filename and "
                     "an elaborated module scope");
      invalid = true;
      continue;
    }
    std::optional<std::string> logFilename;
    SDFScaleFactors scaling;
    std::optional<SDFMTMSelection> mtm =
        annotationMTMSelection(*call, sourceManager, logFilename, scaling);
    if (!mtm) {
      invalid = true;
      continue;
    }
    // IEEE 1800-2023 32.9, Table 32-5: TOOL_CONTROL "annotates the value as
    // selected by the simulator". That is the --timing min:typ:max selection,
    // the same one that applies to the design's own min:typ:max expressions.
    const bool followsTool = *mtm == SDFMTMSelection::ToolControl;
    if (followsTool) {
      using slang::ast::MinTypMax;
      switch (compilation.getOptions().minTypMax) {
      case MinTypMax::Min:
        *mtm = SDFMTMSelection::Minimum;
        break;
      case MinTypMax::Typ:
        *mtm = SDFMTMSelection::Typical;
        break;
      case MinTypMax::Max:
        *mtm = SDFMTMSelection::Maximum;
        break;
      }
    }
    std::shared_ptr<const ParsedSDF> sdf;
    std::shared_ptr<const std::string> annotationFilename;
    auto cachedSDF = parsedSDFCache.find(*filename);
    if (cachedSDF != parsedSDFCache.end()) {
      sdf = cachedSDF->second.contents;
      annotationFilename = cachedSDF->second.filename;
      if (!sdf) {
        invalid = true;
        continue;
      }
    } else {
      if (parsedSDFCache.size() == maxStaticSDFCacheFiles) {
        callDiagnostic(sourceManager, *call, "error",
                       "static SDF annotation file-count resource limit "
                       "exceeded");
        invalid = true;
        continue;
      }
      annotationFilename = std::make_shared<const std::string>(*filename);
      // IEEE 1800-2017 32.3 and 32.9 permit repeated annotation files. Cache
      // failed I/O/import states too: later calls see the same deterministic
      // failure without reparsing hostile text or multiplying diagnostics.
      auto [newCacheEntry, inserted] = parsedSDFCache.try_emplace(
          *annotationFilename, CachedSDF{annotationFilename, nullptr});
      (void)inserted;
      ErrorOr<std::unique_ptr<MemoryBuffer>> buffer =
          MemoryBuffer::getFile(*filename, /*IsText=*/true);
      if (!buffer) {
        callDiagnostic(sourceManager, *call, "error",
                       Twine("could not read SDF file '") + *filename +
                           "': " + buffer.getError().message());
        invalid = true;
        continue;
      }
      size_t sourceBytes = (*buffer)->getBufferSize();
      if (sourceBytes > maxStaticSDFFileBytes) {
        callDiagnostic(sourceManager, *call, "error",
                       Twine("SDF file exceeds the ") +
                           formatByteLimit(maxStaticSDFFileBytes) +
                           " static annotation resource limit");
        invalid = true;
        continue;
      }
      if (sourceBytes > maxStaticSDFCacheBytes - parsedSDFCacheBytes) {
        callDiagnostic(sourceManager, *call, "error",
                       "static SDF annotation aggregate byte resource limit "
                       "exceeded");
        invalid = true;
        continue;
      }
      parsedSDFCacheBytes += sourceBytes;
      // Production and talos-translate share this exact typed Clause 32
      // normalization boundary. The database consumes that transient IR and
      // retains no SDF operation or runtime state.
      auto sdfModule = importSDF(*filename, (*buffer)->getBuffer(), sdfContext,
                                 true, maxStaticSDFFileBytes);
      std::optional<ParsedSDF> parsed =
          failed(sdfModule) ? std::nullopt : consumeSDFIR(**sdfModule);
      if (!parsed) {
        invalid = true;
        continue;
      }
      std::optional<size_t> entryCount = countParsedSDFEntries(*parsed);
      if (!entryCount ||
          *entryCount > maxStaticSDFCacheEntries - parsedSDFCacheEntries) {
        callDiagnostic(sourceManager, *call, "error",
                       "static SDF annotation parsed-entry resource limit "
                       "exceeded");
        invalid = true;
        continue;
      }
      parsedSDFCacheEntries += *entryCount;
      sdf = std::make_shared<const ParsedSDF>(std::move(*parsed));
      newCacheEntry->second.contents = sdf;
    }

    // IEEE 1800-2023 32.9 (lrm-2023.txt:61511–61512) calls for one log
    // entry per annotation. Freeze Talos's text format here and write it
    // when the system task executes. Source locations use the SDF basename
    // and one-based line and column. Values are in femtoseconds.
    std::string logText;
    StringRef basename = sys::path::filename(*filename);
    auto logSkipped = [&](unsigned line, unsigned column, StringRef kind,
                          StringRef detail) {
      if (logFilename)
        sdf::appendAnnotationLogEntry(logText, basename, line, column, kind,
                                      detail, {}, /*skipped=*/true);
    };
    auto logUpdate = [&](StringRef kind, const slang::ast::Symbol &symbol,
                         const SDFAnnotationDatabase::DelayAnnotation &update) {
      if (!logFilename)
        return;
      std::vector<sdf::AnnotationLogField> fields;
      auto collectFields =
          [&](std::string_view name,
              const SDFAnnotationDatabase::DelayFields &values) {
            for (auto [index, value] : llvm::enumerate(values.delays))
              if (value)
                fields.push_back({name, index, std::to_string(*value) + "fs"});
          };
      collectFields("value", update);
      if (update.limits) {
        collectFields("reject", (*update.limits)[0]);
        collectFields("error", (*update.limits)[1]);
      }
      unsigned corner = unsigned(*mtm);
      if (update.percentLimits && corner < update.percentLimits->size())
        for (auto [index, percent] :
             llvm::enumerate((*update.percentLimits)[corner]))
          if (percent)
            fields.push_back({"percent", index, *percent});
      sdf::appendAnnotationLogEntry(logText, basename, update.line,
                                    update.column, kind,
                                    symbol.getHierarchicalPath(), fields);
    };

    std::string scopePath = scope->getHierarchicalPath();
    for (const ParsedCell &cell : sdf->cells) {
      SmallVector<const slang::ast::InstanceSymbol *, 2> targets;
      if (cell.wildcard) {
        for (const auto &entry : inventory.instances) {
          if (annotationApplicationWork == maxAnnotationApplicationWork) {
            errs() << *filename << ':' << cell.line << ':' << cell.column
                   << ": error: static SDF annotation application-work "
                      "resource limit exceeded\n";
            return nullptr;
          }
          ++annotationApplicationWork;
          StringRef path = entry.getKey();
          bool inScope = path == scopePath ||
                         (path.starts_with(scopePath) &&
                          path.drop_front(scopePath.size()).starts_with("."));
          if (inScope && entry.getValue()->body.name == cell.cellType)
            targets.push_back(entry.getValue());
        }
      } else if (cell.instance.empty()) {
        if (scope->body.name == cell.cellType)
          targets.push_back(scope);
      } else {
        std::string relative = normalizeInstance(cell.instance, sdf->divider);
        const slang::ast::InstanceSymbol *target = nullptr;
        std::string nested = (Twine(scopePath) + "." + relative).str();
        auto found = inventory.instances.find(nested);
        if (found != inventory.instances.end())
          target = found->second;
        // IEEE 1800-2017 32.9: module_instance is the annotation root.
        // Accept an already-rooted spelling only when it is still contained
        // by that hierarchy; never fall back to a global sibling instance.
        bool rootedInScope =
            !relative.empty() && (relative == scopePath ||
                                  (StringRef(relative).starts_with(scopePath) &&
                                   StringRef(relative)
                                       .drop_front(scopePath.size())
                                       .starts_with(".")));
        if (!target && rootedInScope) {
          auto rooted = inventory.instances.find(relative);
          if (rooted != inventory.instances.end())
            target = rooted->second;
        }
        if (target && target->body.name == cell.cellType)
          targets.push_back(target);
      }

      if (targets.empty()) {
        logSkipped(cell.line, cell.column, "CELL",
                   cell.instance.empty() ? cell.cellType : cell.instance);
        // IEEE 1800-2017 32.3 requires a warning for timing data that cannot
        // be annotated, while unrelated SDF constructs are ignored silently.
        errs() << *filename << ':' << cell.line << ':' << cell.column
               << ": warning: SDF CELL did not match an elaborated instance\n";
        continue;
      }

      for (const ParsedCell::UnsupportedTimingData &unsupported :
           cell.unsupportedTimingData) {
        logSkipped(unsupported.line, unsupported.column, "CELL item",
                   unsupported.description);
        errs() << *filename << ':' << unsupported.line << ':'
               << unsupported.column
               << ": warning: unsupported SDF timing data in matching CELL: "
               << unsupported.description << '\n';
      }

      for (const slang::ast::InstanceSymbol *target : targets) {
        auto [cached, inserted] = pathCache.try_emplace(target);
        if (inserted) {
          TimingPathInventory paths;
          target->body.visit(paths);
          cached->second = std::move(paths.paths);
        }
        std::optional<slang::TimeScale> timeScale = target->body.getTimeScale();
        uint64_t precisionFs =
            timeScale ? timeScaleValueFemtoseconds(timeScale->precision) : 0;
        for (const ParsedIOPath &annotation : cell.paths) {
          bool matched = false;
          for (const slang::ast::TimingPathSymbol *path : cached->second) {
            if (annotationApplicationWork == maxAnnotationApplicationWork) {
              // Clause 32.4 matching is compile-time work. Bound failed and
              // successful candidates together with earlier call-order and
              // wildcard probes so no hostile cross product can evade the
              // design-global application-work budget.
              errs() << *filename << ':' << annotation.line << ':'
                     << annotation.column
                     << ": error: static SDF annotation application-work "
                        "resource limit exceeded\n";
              return nullptr;
            }
            ++annotationApplicationWork;
            if (!pathMatches(*path, annotation))
              continue;
            matched = true;
            if (matchedDelayUpdates == maxMatchedDelayUpdates) {
              // This Clause 32 annotation-update limit is design-global.
              // Stop immediately so a hostile wildcard cannot amplify either
              // work or diagnostics after the permanent bound is reached.
              errs() << *filename << ':' << annotation.line << ':'
                     << annotation.column
                     << ": error: static SDF annotation-update resource "
                        "limit exceeded\n";
              return nullptr;
            }
            ++matchedDelayUpdates;
            SDFAnnotationDatabase::DelayAnnotation update;
            update.kind = annotation.kind;
            update.filename = annotationFilename;
            update.line = annotation.line;
            update.column = annotation.column;
            update.fileOrder = fileOrder;
            auto roundFields = [&](SDFAnnotationDatabase::DelayFields &fields,
                                   ArrayRef<ParsedIOPath::DelayValue> values) {
              for (const auto &value : values) {
                std::optional<int64_t> rounded;
                if (!selectDelayValue(value, *mtm, sdf->timeScaleFs,
                                      precisionFs, scaling, rounded))
                  return false;
                fields.delays.push_back(rounded);
              }
              if (followsTool && collectTimingCorners)
                retainInactiveSDFFields(fields, values, *mtm, sdf->timeScaleFs,
                                        precisionFs, scaling);
              return true;
            };
            update.explicitPulseFields = annotation.pulseFields;
            if (update.explicitPulseFields)
              update.limits = std::make_unique<
                  std::array<SDFAnnotationDatabase::DelayFields, 2>>();
            if (!roundFields(update, annotation.delays) ||
                (update.limits &&
                 (!roundFields((*update.limits)[0], annotation.rejectLimits) ||
                  !roundFields((*update.limits)[1], annotation.errorLimits)))) {
              errs() << *filename << ':' << annotation.line << ':'
                     << annotation.column
                     << ": error: SDF delay is incompatible with target "
                        "precision\n";
              invalid = true;
              continue;
            }
            // IEEE 1800-2017 32.5/.6 make ABSOLUTE replacement and INCREMENT
            // addition observable in annotation order. Retain only this
            // bounded compile-time sequence; semantic import folds it into
            // the existing Clause 30 delay attribute.
            logUpdate("IOPATH", *path, update);
            result->timingPathAnnotations[path].push_back(std::move(update));
          }
          if (!matched) {
            logSkipped(annotation.line, annotation.column, "IOPATH",
                       target->getHierarchicalPath());
            errs() << *filename << ':' << annotation.line << ':'
                   << annotation.column
                   << ": warning: SDF IOPATH did not match a specify path\n";
          }
        }

        if (cell.timingChecks.empty() && cell.labels.empty() &&
            cell.pulses.empty() && cell.interconnects.empty())
          continue;
        auto [specified, specifyInserted] = specifyCache.try_emplace(target);
        if (specifyInserted) {
          SpecifyInventory specify;
          target->body.visit(specify);
          specified->second = std::move(specify);
        }
        const SpecifyInventory &specify = specified->second;
        auto roundValue = [&](const ParsedIOPath::DelayValue &value,
                              unsigned line, unsigned column,
                              std::optional<int64_t> &out) {
          if (selectDelayValue(value, *mtm, sdf->timeScaleFs, precisionFs,
                               scaling, out))
            return true;
          errs() << *filename << ':' << line << ':' << column
                 << ": error: SDF delay is incompatible with target "
                    "precision\n";
          invalid = true;
          return false;
        };
        auto chargeWork = [&](unsigned line, unsigned column) {
          if (annotationApplicationWork == maxAnnotationApplicationWork) {
            errs() << *filename << ':' << line << ':' << column
                   << ": error: static SDF annotation application-work "
                      "resource limit exceeded\n";
            return false;
          }
          ++annotationApplicationWork;
          return true;
        };

        // IEEE 1800-2023 32.4.2: map each SDF timing check onto the matching
        // SystemVerilog checks and replace the limit in that argument slot.
        for (const ParsedTimingCheck &annotation : cell.timingChecks) {
          bool matched = false;
          SmallVector<TimingCheckTarget, 4> targetsForKind =
              timingCheckTargets(annotation.kind);
          // SDF SETUP, HOLD and SETUPHOLD name the data event first, as in the
          // 32.4.2 examples. Every other SDF check names its reference event
          // first (RECOVERY control then clock, NOCHANGE clock then data), and
          // the SystemVerilog reference event comes first except for $setup.
          bool sdfDataFirst = annotation.kind == sdf::TimingCheckKind::Setup ||
                              annotation.kind == sdf::TimingCheckKind::Hold ||
                              annotation.kind == sdf::TimingCheckKind::SetupHold;
          for (const slang::ast::SystemTimingCheckSymbol *check :
               specify.checks) {
            if (!chargeWork(annotation.line, annotation.column))
              return nullptr;
            auto arguments = check->getArguments();
            bool singleEvent = annotation.events.size() == 1;
            if (arguments.size() < (singleEvent ? 1u : 2u))
              continue;
            bool swap =
                !singleEvent &&
                sdfDataFirst !=
                    (check->timingCheckKind ==
                     slang::ast::SystemTimingCheckKind::Setup);
            bool eventsMatch = true;
            for (size_t index = 0; index != annotation.events.size(); ++index)
              eventsMatch &= timingEventMatches(
                  *check, arguments[swap ? 1 - index : index],
                  annotation.events[index], annotation.edges[index],
                  annotation.conditions[index]);
            auto slotExpression = [&](size_t slot) {
              return slot < arguments.size() ? arguments[slot].expr : nullptr;
            };
            if (!eventsMatch ||
                !conditionMatches(*check, slotExpression(5),
                                  annotation.timestampCondition) ||
                !conditionMatches(*check, slotExpression(6),
                                  annotation.timecheckCondition))
              continue;
            std::array<const ParsedIOPath::DelayValue *, 4> limits{};
            unsigned fieldCount = 0;
            for (const TimingCheckTarget &entry : targetsForKind)
              if (entry.kind == check->timingCheckKind &&
                  entry.limit < annotation.limits.size()) {
                limits[entry.slot] = &annotation.limits[entry.limit];
                fieldCount = std::max(fieldCount, entry.slot + 1);
              }
            if (!fieldCount)
              continue;
            matched = true;

            SDFAnnotationDatabase::DelayAnnotation update;
            update.filename = annotationFilename;
            update.line = annotation.line;
            update.column = annotation.column;
            update.fileOrder = fileOrder;
            update.delays.resize(fieldCount);
            bool representable = true;
            for (auto [slot, limit] :
                 llvm::enumerate(ArrayRef(limits).take_front(fieldCount)))
              if (limit &&
                  !roundValue(*limit, annotation.line, annotation.column,
                              update.delays[slot])) {
                representable = false;
                break;
              }
            if (!representable)
              continue;
            if (followsTool && collectTimingCorners)
              retainInactiveSDFFields(
                  update, fieldCount, [&](size_t slot) { return limits[slot]; },
                  *mtm, sdf->timeScaleFs, precisionFs, scaling);
            if (!update.inactive &&
                llvm::none_of(update.delays,
                              [](auto value) { return value.has_value(); }))
              continue;
            if (matchedDelayUpdates == maxMatchedDelayUpdates) {
              errs() << *filename << ':' << annotation.line << ':'
                     << annotation.column
                     << ": error: static SDF annotation-update resource "
                        "limit exceeded\n";
              return nullptr;
            }
            ++matchedDelayUpdates;
            logUpdate("TIMINGCHECK", *check, update);
            result->timingCheckAnnotations[check].push_back(std::move(update));
          }
          if (!matched) {
            logSkipped(annotation.line, annotation.column, "TIMINGCHECK",
                       target->getHierarchicalPath());
            errs() << *filename << ':' << annotation.line << ':'
                   << annotation.column
                   << ": warning: SDF TIMINGCHECK did not match a timing "
                      "check\n";
          }
        }

        // IEEE 1800-2023 32.4.3: LABEL annotates the specparam of that name.
        for (const ParsedLabel &annotation : cell.labels) {
          bool matched = false;
          for (const slang::ast::SpecparamSymbol *specparam :
               specify.specparams) {
            if (!chargeWork(annotation.line, annotation.column))
              return nullptr;
            if (specparam->name != annotation.name)
              continue;
            matched = true;
            SDFAnnotationDatabase::DelayAnnotation update;
            update.kind = annotation.kind;
            update.filename = annotationFilename;
            update.line = annotation.line;
            update.column = annotation.column;
            std::optional<int64_t> rounded;
            if (!roundValue(annotation.value, annotation.line,
                            annotation.column, rounded))
              break;
            update.fileOrder = fileOrder;
            update.delays.push_back(rounded);
            if (followsTool && collectTimingCorners)
              retainInactiveSDFFields(update, ArrayRef(&annotation.value, 1),
                                      *mtm, sdf->timeScaleFs, precisionFs,
                                      scaling);
            if (!rounded && !update.inactive)
              continue;
            if (matchedDelayUpdates == maxMatchedDelayUpdates) {
              errs() << *filename << ':' << annotation.line << ':'
                     << annotation.column
                     << ": error: static SDF annotation-update resource "
                        "limit exceeded\n";
              return nullptr;
            }
            ++matchedDelayUpdates;
            logUpdate("LABEL", *specparam, update);
            result->specparamAnnotations[specparam].push_back(
                std::move(update));
          }
          if (!matched) {
            logSkipped(annotation.line, annotation.column, "LABEL",
                       target->getHierarchicalPath());
            errs() << *filename << ':' << annotation.line << ':'
                   << annotation.column
                   << ": warning: SDF LABEL did not match a specparam\n";
          }
        }

        // IEEE 1800-2023 32.4.4: annotate the internal net of the load port.
        for (const ParsedInterconnect &annotation : cell.interconnects) {
          if (!chargeWork(annotation.line, annotation.column))
            return nullptr;
          const slang::ast::PortSymbol *load =
              annotation.load.index
                  ? nullptr
                  : resolveModulePort(*target, annotation.load.name,
                                      sdf->divider);
          using slang::ast::ArgumentDirection;
          if (!load || !load->internalSymbol ||
              load->direction == ArgumentDirection::Out ||
              load->direction == ArgumentDirection::Ref) {
            logSkipped(annotation.line, annotation.column, "INTERCONNECT",
                       annotation.load.name);
            errs() << *filename << ':' << annotation.line << ':'
                   << annotation.column
                   << ": warning: SDF interconnect load did not match an "
                      "input or inout module port\n";
            continue;
          }
          // An inout's net carries signals both ways, so one direction's delay
          // cannot be a delayed driver of the load's net.
          if (load->direction == ArgumentDirection::InOut) {
            logSkipped(annotation.line, annotation.column, "INTERCONNECT",
                       annotation.load.name);
            errs() << *filename << ':' << annotation.line << ':'
                   << annotation.column
                   << ": warning: SDF interconnect delay to an inout module "
                      "port is not applied\n";
            continue;
          }
          if (annotation.source) {
            const slang::ast::PortSymbol *source =
                annotation.source->index
                    ? nullptr
                    : resolveModulePort(*target, annotation.source->name,
                                        sdf->divider);
            if (!source || source->direction == ArgumentDirection::In)
              errs() << *filename << ':' << annotation.line << ':'
                     << annotation.column
                     << ": warning: SDF interconnect source did not match an "
                        "output or inout module port\n";
          }
          SDFAnnotationDatabase::DelayAnnotation update;
          update.kind = annotation.kind;
          update.filename = annotationFilename;
          update.line = annotation.line;
          update.column = annotation.column;
          SmallVector<std::optional<int64_t>, 3> values;
          bool roundedAll = true;
          for (const ParsedIOPath::DelayValue &value : annotation.delays) {
            std::optional<int64_t> rounded;
            roundedAll &=
                roundValue(value, annotation.line, annotation.column, rounded);
            values.push_back(rounded);
          }
          if (!roundedAll || values.empty())
            continue;
          // IEEE 1800-2023 28.16 expands one, two, or three delays to the
          // rise, fall, and turn-off delays.
          if (values.size() == 1)
            update.delays = {values[0], values[0], values[0]};
          else if (values.size() == 2)
            update.delays = {values[0], values[1],
                             values[0] && values[1]
                                 ? std::optional<int64_t>(
                                       std::min(*values[0], *values[1]))
                                 : std::nullopt};
          else
            update.delays.assign(values.begin(), values.end());
          if (matchedDelayUpdates == maxMatchedDelayUpdates) {
            errs() << *filename << ':' << annotation.line << ':'
                   << annotation.column
                   << ": error: static SDF annotation-update resource limit "
                      "exceeded\n";
            return nullptr;
          }
          ++matchedDelayUpdates;
          logUpdate("INTERCONNECT", *load->internalSymbol, update);
          result->interconnectAnnotations[load->internalSymbol].push_back(
              std::move(update));
        }

        // IEEE 1800-2023 30.7.3: PATHPULSE sets the reject and error limits
        // of the matching path, or of every path when no ports are given.
        for (const ParsedPulse &annotation : cell.pulses) {
          bool matched = false;
          std::shared_ptr<
              const SDFAnnotationDatabase::DelayAnnotation::PercentLimits>
              percentLimits;
          const std::array fields{annotation.reject, annotation.error};
          if (annotation.percent) {
            auto banks = std::make_shared<
                SDFAnnotationDatabase::DelayAnnotation::PercentLimits>();
            for (auto [corner, bank] : llvm::enumerate(*banks))
              for (auto [index, field] : llvm::enumerate(fields))
                if (const auto &value =
                        selectDecimal(field, followsTool && collectTimingCorners
                                                 ? SDFMTMSelection(corner)
                                                 : *mtm))
                  bank[index] = freezePulsePercent(*value);
            percentLimits = std::move(banks);
          }
          for (const slang::ast::TimingPathSymbol *path : cached->second) {
            if (!chargeWork(annotation.line, annotation.column))
              return nullptr;
            if (annotation.input) {
              auto inputs = path->getInputs();
              auto outputs = path->getOutputs();
              if (inputs.size() != 1 || outputs.size() != 1 ||
                  !terminalMatches(*path, inputs.front(), *annotation.input) ||
                  !terminalMatches(*path, outputs.front(), *annotation.output))
                continue;
            }
            SDFAnnotationDatabase::DelayAnnotation update;
            update.kind = SDFAnnotationDatabase::DelayAnnotation::Kind::Absolute;
            update.filename = annotationFilename;
            update.line = annotation.line;
            update.column = annotation.column;
            update.fileOrder = fileOrder;
            update.percentLimits = percentLimits;
            bool valid = true;
            if (!annotation.percent) {
              for (const auto &field : fields) {
                std::optional<int64_t> rounded;
                if (!selectDelayValue(field, *mtm, sdf->timeScaleFs,
                                      precisionFs, scaling, rounded)) {
                  valid = false;
                  break;
                }
                update.delays.push_back(rounded);
              }
              if (followsTool && collectTimingCorners)
                retainInactiveSDFFields(update, fields, *mtm, sdf->timeScaleFs,
                                        precisionFs, scaling);
            }
            if (!valid) {
              errs() << *filename << ':' << annotation.line << ':'
                     << annotation.column
                     << ": error: SDF pulse limit is out of range\n";
              invalid = true;
              break;
            }
            if (matchedDelayUpdates == maxMatchedDelayUpdates) {
              errs() << *filename << ':' << annotation.line << ':'
                     << annotation.column
                     << ": error: static SDF annotation-update resource limit "
                        "exceeded\n";
              return nullptr;
            }
            ++matchedDelayUpdates;
            matched = true;
            logUpdate("PATHPULSE", *path, update);
            result->pathPulseAnnotations[path].push_back(std::move(update));
          }
          if (!matched) {
            logSkipped(annotation.line, annotation.column, "PATHPULSE",
                       target->getHierarchicalPath());
            errs() << *filename << ':' << annotation.line << ':'
                   << annotation.column
                   << ": warning: SDF PATHPULSE did not match a specify "
                      "path\n";
          }
        }
      }
    }
    if (logFilename) {
      result->logs.try_emplace(
          call, SDFAnnotationDatabase::AnnotationLog{std::move(*logFilename),
                                                     std::move(logText)});
    }
    result->appliedCalls.insert(call);
  }

  if (invalid)
    return nullptr;
  return result;
}

} // namespace talos::frontend
