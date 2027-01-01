//===- SDFTest.cpp - The shared implementation of SDF annotation ----------===//

#include "talos/Runtime/SDFAnnotator.h"

#include "gtest/gtest.h"

#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

using namespace talos;
using namespace talos::sdf;

namespace {

std::optional<LabelValue> evaluate(std::string_view text,
                                   std::vector<LabelValue> parameters = {}) {
  std::string lines(text);
  std::replace(lines.begin(), lines.end(), ' ', '\n');
  return LabelExpression::evaluate(
      lines, [&](uint32_t index) -> std::optional<LabelValue> {
        if (index < parameters.size())
          return parameters[index];
        return std::nullopt;
      });
}

std::string encoded(std::string_view text,
                    std::vector<LabelValue> parameters = {}) {
  auto value = evaluate(text, std::move(parameters));
  return value ? value->encode() : "none";
}

LabelValue integer(int64_t value, unsigned width = 32, bool isSigned = true) {
  return LabelValue::makeInteger({static_cast<uint64_t>(value)}, 64, true)
      .resize(width, isSigned, true);
}

TEST(SDFLabelTest, ArithmeticOfEachWidth) {
  EXPECT_EQ(encoded("b+ i32,s,5 i32,s,fffffffe"), "i32,s,3");
  EXPECT_EQ(encoded("b* i64,u,ffffffffffffffff i64,u,2"),
            "i64,u,fffffffffffffffe");
  // 65, 128 and 200 bits: a carry crosses each word.
  EXPECT_EQ(encoded("b+ i65,u,ffffffffffffffff i65,u,1"),
            "i65,u,10000000000000000");
  EXPECT_EQ(encoded("b* i128,u,10000000000000001 i128,u,10000000000000001"),
            "i128,u,20000000000000001");
  EXPECT_EQ(encoded("b- i200,u,100000000000000000000000000000000 i200,u,1"),
            "i200,u,ffffffffffffffffffffffffffffffff");
  EXPECT_EQ(encoded("b/ i200,u,100000000000000000000000000000000 i200,u,10"),
            "i200,u,10000000000000000000000000000000");
  EXPECT_EQ(encoded("b% i130,u,300000000000000000000000000000005 i130,u,8"),
            "i130,u,5");
  EXPECT_EQ(encoded("b<< i129,u,1 i32,s,80"),
            "i129,u,100000000000000000000000000000000");
  EXPECT_EQ(encoded("b>>> i70,s,200000000000000000 i32,s,44"),
            "i70,s,3ffffffffffffffffe");
}

TEST(SDFLabelTest, SignedDivisionTruncates) {
  // 11.4.3
  EXPECT_EQ(encoded("b/ i32,s,fffffff9 i32,s,2"), "i32,s,fffffffd");
  EXPECT_EQ(encoded("b% i32,s,fffffff9 i32,s,2"), "i32,s,ffffffff");
  EXPECT_EQ(encoded("b% i32,s,7 i32,s,fffffffe"), "i32,s,1");
  EXPECT_EQ(encoded("b/ i32,s,7 i32,s,0"), "none");
}

TEST(SDFLabelTest, Power) {
  // Table 11-4
  EXPECT_EQ(encoded("b** i32,s,3 i32,s,4"), "i32,s,51");
  EXPECT_EQ(encoded("b** i32,s,2 i32,s,ffffffff"), "i32,s,0");
  EXPECT_EQ(encoded("b** i32,s,ffffffff i32,s,fffffffd"), "i32,s,ffffffff");
  EXPECT_EQ(encoded("b** i32,s,0 i32,s,ffffffff"), "none");
  EXPECT_EQ(encoded("b** i32,s,0 i32,s,0"), "i32,s,1");
}

TEST(SDFLabelTest, OnlyNeededOperands) {
  // 11.4.7 and 11.4.11
  const std::string bad = "b/ i32,s,1 i32,s,0";
  EXPECT_EQ(encoded("? i1,u,1 i32,s,7 " + bad), "i32,s,7");
  EXPECT_EQ(encoded("? i1,u,0 " + bad + " i32,s,7"), "i32,s,7");
  EXPECT_EQ(encoded("? i1,u,1 " + bad + " i32,s,7"), "none");
  EXPECT_EQ(encoded("b&& i1,u,0 " + bad), "i1,u,0");
  EXPECT_EQ(encoded("b|| i1,u,1 " + bad), "i1,u,1");
  EXPECT_EQ(encoded("b-> i1,u,0 " + bad), "i1,u,1");
  EXPECT_EQ(encoded("b&& i1,u,1 " + bad), "none");
  EXPECT_EQ(encoded("b&& " + bad + " i1,u,0"), "i1,u,0");
  EXPECT_EQ(encoded("b|| " + bad + " i1,u,1"), "i1,u,1");
  EXPECT_EQ(encoded("b-> " + bad + " i1,u,1"), "i1,u,1");
  EXPECT_EQ(encoded("b|| " + bad + " i1,u,0"), "none");
  EXPECT_EQ(encoded("? i1,u,1 i32,s,7 x2 p0 p1"), "i32,s,7");
  EXPECT_EQ(encoded("x1 p0", {integer(1)}), "none");
}

TEST(SDFLabelTest, Comparisons) {
  EXPECT_EQ(encoded("b< i32,s,ffffffff i32,s,1"), "i1,u,1");
  EXPECT_EQ(encoded("b< i32,u,ffffffff i32,s,1"), "i1,u,0");
  EXPECT_EQ(encoded("b>= i130,u,200000000000000000000000000000000 i130,u,1"),
            "i1,u,1");
  EXPECT_EQ(encoded("b== r4004000000000000 r4004000000000000"), "i1,u,1");
}

TEST(SDFLabelTest, Conversions) {
  // 6.12.1: 2.5 rounds to 3 and -2.5 to -3.
  EXPECT_EQ(encoded("c32,s r4004000000000000"), "i32,s,3");
  EXPECT_EQ(encoded("c32,s rc004000000000000"), "i32,s,fffffffd");
  EXPECT_EQ(encoded("c32,s r7ff0000000000000"), "none");
  // The type of the operand decides about the sign, or the new type (11.8.2).
  EXPECT_EQ(encoded("c70,u i8,s,ff"), "i70,u,3fffffffffffffffff");
  EXPECT_EQ(encoded("e70,u i8,s,ff"), "i70,u,ff");
  EXPECT_EQ(encoded("e70,s i8,u,ff"), "i70,s,3fffffffffffffffff");
  // 2^64 + 2^11 lies between two doubles; the lowest bit decides.
  EXPECT_EQ(encoded("cr i70,u,10000000000000800"), "r43f0000000000000");
  EXPECT_EQ(encoded("cr i70,u,10000000000000801"), "r43f0000000000001");
  EXPECT_EQ(encoded("cr i70,s,3fffffffffffffffff"), "rbff0000000000000");
}

TEST(SDFLabelTest, Reductions) {
  EXPECT_EQ(encoded("u& i70,u,3fffffffffffffffff"), "i1,u,1");
  EXPECT_EQ(encoded("u~& i70,u,3fffffffffffffffff"), "i1,u,0");
  EXPECT_EQ(encoded("u^ i70,u,200000000000000001"), "i1,u,0");
  EXPECT_EQ(encoded("u~| i70,u,0"), "i1,u,1");
  EXPECT_EQ(encoded("u- i70,s,1"), "i70,s,3fffffffffffffffff");
}

TEST(SDFLabelTest, BadTextHasNoValue) {
  for (const char *text :
       {"", "b+ i32,s,1", "i32,s,1 i32,s,1", "i0,s,1", "i32", "i32,s,", "q",
        "b+ i32,s,1 i16,s,1", "i99999999,u,1", "p7"})
    EXPECT_EQ(encoded(text), "none") << text;
  std::string deep;
  for (int i = 0; i != 100000; ++i)
    deep += "u- ";
  EXPECT_EQ(encoded(deep + "i32,s,1"), "none");
}

TEST(SDFLabelTest, LabelRoundsAnIntegerOnce) {
  constexpr uint64_t ns = 1'000'000;
  auto apply = [](LabelValue old, int64_t fs, bool increment) {
    return applyLabel(old, fs, ns, increment)->encode();
  };
  EXPECT_EQ(apply(integer(3), 2'500'000, false), "i32,s,3");
  EXPECT_EQ(apply(integer(3), 2'499'999, false), "i32,s,2");
  EXPECT_EQ(apply(integer(3), 1'500'000, true), "i32,s,5");
  EXPECT_EQ(apply(integer(3), -500'000, true), "i32,s,3");
  EXPECT_EQ(apply(integer(-3), -500'000, true), "i32,s,fffffffc");
  EXPECT_EQ(apply(LabelValue::makeInteger({0, 0, 1}, 200, false), ns, true),
            "i200,u,100000000000000000000000000000001");
  EXPECT_EQ(apply(LabelValue::makeReal(1.5), 250'000, true),
            LabelValue::makeReal(1.75).encode());
  EXPECT_EQ(apply(LabelValue::makeReal(1, true), 100'000, false),
            LabelValue::makeReal(double(0.1f), true).encode());
}

TEST(SDFLabelTest, WideConstantAndSignedHalfIncrement) {
  EXPECT_EQ(encoded("i65537,u,3"), "i65537,u,3");
  auto large = integer(1, 65537, true);
  EXPECT_EQ(applyLabel(large, -500, 1000, true), large);
  EXPECT_EQ(applyLabel(large, -1500, 1000, true), integer(-1, 65537, true));
  EXPECT_EQ(applyLabel(large, INT64_MIN, 1, false),
            integer(INT64_MIN, 65537, true));
}

TEST(SDFLabelTest, TimesRoundToThePrecision) {
  constexpr uint64_t ns = 1'000'000, ps = 1000;
  EXPECT_EQ(labelFemtoseconds(LabelValue::makeReal(1.2346), ns, ps, true),
            1'235'000);
  // The double next to 1.2345 is smaller, so its exact product with 1000 is
  // below the half.
  EXPECT_EQ(labelFemtoseconds(LabelValue::makeReal(1.2345), ns, ps, true),
            1'234'000);
  EXPECT_EQ(labelFemtoseconds(integer(-4), ns, ps, true), 0);
  EXPECT_EQ(labelFemtoseconds(integer(-4), ns, ps, false), -4'000'000);
  EXPECT_EQ(labelFemtoseconds(LabelValue::makeInteger({0, 1}, 100, false), ns,
                              ps, true),
            std::nullopt);
  EXPECT_EQ(labelFemtoseconds(LabelValue::makeReal(1e300), ns, ps, true),
            std::nullopt);
}

TEST(TimingPathDelaysTest, RealTimesRoundTheExactProduct) {
  using timing::realFemtoseconds;
  EXPECT_EQ(realFemtoseconds(0.5, 1, 1), 1);
  EXPECT_EQ(realFemtoseconds(std::nextafter(0.5, 0), 1, 1), 0);
  EXPECT_EQ(realFemtoseconds(-0.5, 1, 1), -1);
  // 1.0005 is a little less than its decimal spelling, so the exact product is
  // below the half although the product in binary64 is 1000.5.
  EXPECT_EQ(1.0005 * 1000, 1000.5);
  EXPECT_EQ(realFemtoseconds(1.0005, 1000, 1),
            std::fma(1.0005, 1000, -1000.5) < 0 ? 1000 : 1001);
  // 2^53 + 1 is no double, but it is the exact product.
  EXPECT_EQ(
      realFemtoseconds(0x1p53 / 3 + 0.0, 3, 1),
      static_cast<int64_t>(3 * static_cast<__int128>(0x1p53 / 3 * 4) / 4) +
          ((3 * static_cast<__int128>(0x1p53 / 3 * 4)) % 4 >= 2));
  EXPECT_EQ(realFemtoseconds(NAN, 1, 1), std::nullopt);
  EXPECT_EQ(realFemtoseconds(0x1p63, 1, 1), std::nullopt);
}

// A condition of the source and one of an SDF file.
bool sameCondition(std::string_view source, std::string_view sdf) {
  std::string text =
      PathCondition::sourceText(source, [](std::string_view name) {
        if (name == "ONE")
          return PathCondition::constant("0001", false);
        if (name == "MINUS")
          return PathCondition::constant("11111111", true);
        return std::string();
      });
  std::string record = "(COND " + std::string(sdf) + " (IOPATH a y (1)))";
  syntax::SDFParser parser(record, 1 << 20,
                           [](unsigned, unsigned, std::string_view) {});
  auto node = parser.parse();
  return node && PathCondition::matches(text, PathCondition::condition(*node));
}

TEST(SDFConditionTest, NumbersCompareByValue) {
  // 5.7.1
  EXPECT_TRUE(sameCondition("m == 2'b01", "m == 1"));
  EXPECT_TRUE(sameCondition("m == 2'b01", "m==2'b01"));
  EXPECT_TRUE(sameCondition("m == 2 'b 0_1", "m == 2'b01"));
  EXPECT_TRUE(
      sameCondition("m == 2 /* size */ 'b /* digits */ 01", "m == 'h1"));
  EXPECT_TRUE(sameCondition("m == 4'b1?0z", "m == 4'b1z0Z"));
  EXPECT_TRUE(sameCondition("m == 8'hx", "m == 8'bx"));
  EXPECT_TRUE(sameCondition("m == 8'hF0", "m == 240"));
  EXPECT_TRUE(sameCondition("m == 8'sd255", "m == 4'sb1111"));
  EXPECT_TRUE(
      sameCondition("m == 130'h1_0000_0000_0000_0000_0000_0000_0000_0000",
                    "m == 340282366920938463463374607431768211456"));
  EXPECT_FALSE(sameCondition("m == 2'b01", "m == 2'b10"));
  EXPECT_FALSE(sameCondition("m == 2'b0x", "m == 2'b00"));
  EXPECT_FALSE(sameCondition("m == 4'b1?0z", "m == 4'b100z"));
}

TEST(SDFConditionTest, NamesOfConstants) {
  EXPECT_TRUE(sameCondition("m == ONE", "m == 1'b1"));
  EXPECT_TRUE(sameCondition("m == ONE", "m == ONE"));
  EXPECT_TRUE(sameCondition("m == MINUS", "m == 2'sb11"));
  EXPECT_FALSE(sameCondition("m == ONE", "m == TWO"));
}

TEST(SDFConditionTest, Structure) {
  EXPECT_TRUE(sameCondition("a && (b || c)", "(a && (b||c))"));
  EXPECT_FALSE(sameCondition("a && (b || c)", "a && b || c"));
  EXPECT_FALSE(sameCondition("a && b", "b && a"));
  EXPECT_TRUE(sameCondition("a[3:0] == 4'd5", "a[3:0]==5"));
  EXPECT_FALSE(sameCondition("a[3]", "a[3:3]"));
  EXPECT_TRUE(sameCondition("!a & ~b", "!a&~b"));
  EXPECT_TRUE(sameCondition("a ? b : c", "a ? b : c"));
  EXPECT_FALSE(sameCondition("a && b", "a &&"));
}

//===----------------------------------------------------------------------===//
// The annotator. A Design is what the compiler sees; each test applies a file
// once as a call at the start does and once as a call during simulation does,
// through the text of the table.

constexpr uint64_t ns = 1'000'000, ps = 1000;

struct Result {
  bool good = false;
  AnnotationState state;
  std::vector<std::string> messages;
  std::string log;
  std::set<uint32_t> ports;
};

struct Design : Annotator::Host {
  Table table;
  std::map<uint32_t, AnnotatedTiming> pathTimes, portTimes;
  std::map<uint32_t, AnnotatedCheck> checkLimits;
  std::vector<std::string> *messages = nullptr;

  Design() {
    table.precisionFs = ps;
    instance("top", "top");
  }
  uint32_t instance(std::string path, std::string type,
                    uint64_t precision = ps) {
    table.instances.push_back(
        {std::move(path), std::move(type), ns, precision});
    return uint32_t(table.instances.size() - 1);
  }
  uint32_t path(uint32_t instance, Table::Terminal in, Table::Terminal out,
                int64_t delay) {
    Table::Path &path = table.paths.emplace_back();
    path.instance = instance;
    path.input = std::move(in);
    path.output = std::move(out);
    const auto row = uint32_t(table.paths.size() - 1);
    pathTimes[row].delays.fill(delay);
    pathTimes[row].reject.fill(delay);
    pathTimes[row].error.fill(delay);
    return row;
  }
  uint32_t port(uint32_t instance, std::string name,
                Table::Port::Direction direction = Table::Port::Input) {
    Table::Port &port = table.ports.emplace_back();
    port.instance = instance;
    port.name = std::move(name);
    port.direction = direction;
    port.connected = port.supported = port.separate = true;
    return uint32_t(table.ports.size() - 1);
  }
  uint32_t specparam(uint32_t instance, std::string name, LabelValue value,
                     std::string initializer = {}) {
    Table::Specparam &row = table.specparams.emplace_back();
    row.instance = instance;
    row.name = std::move(name);
    row.value = row.type = value.encode();
    row.initializer = std::move(initializer);
    return uint32_t(table.specparams.size() - 1);
  }

  void report(AnnotationSeverity severity, Position at,
              const std::string &message) override {
    const char *names[] = {"warning", "error"};
    messages->push_back(std::to_string(at.line) + ": " +
                        names[static_cast<int>(severity)] + ": " + message);
  }
  AnnotatedTiming pathTiming(uint32_t row) override {
    return pathTimes.at(row);
  }
  AnnotatedTiming portTiming(uint32_t row) override { return portTimes[row]; }
  AnnotatedCheck checkTimes(uint32_t row) override { return checkLimits[row]; }

  Result run(std::string_view cells, bool late,
             Annotator::Options options = {}) {
    std::string text = "(DELAYFILE (SDFVERSION \"4.0\") (TIMESCALE 1ns)\n" +
                       std::string(cells) + ")";
    Result result;
    messages = &result.messages;
    auto complain = [&](Position at, std::string_view message) {
      report(AnnotationSeverity::Error, at, std::string(message));
    };
    syntax::SDFParser parser(
        text, 1 << 20, [&](unsigned line, unsigned column, std::string_view m) {
          complain({line, column}, m);
        });
    auto root = parser.parse();
    if (!root)
      return result;
    auto file = RecordReader(complain).read(*root);
    if (!file)
      return result;
    std::optional<Table> decoded = late ? Table::decode(table.encode()) : table;
    EXPECT_TRUE(decoded);
    if (late)
      for (uint32_t i = 0; i != table.ports.size(); ++i)
        if (table.ports[i].separate) {
          options.call.knownFile = true;
          options.call.ports.push_back(i);
        }
    options.late = late;
    options.file = "dir/x.sdf";
    if (options.call.corner == 0 && options.call.sourceCorner == 0)
      options.call.corner = options.call.sourceCorner = 1;
    options.log = &result.log;
    AnnotationIndex index(*decoded);
    Annotator annotator(index, result.state, *this, {});
    result.good = annotator.annotate(*file, options);
    result.ports = annotator.namedPorts;
    return result;
  }

  /// Both times must agree.
  Result both(std::string_view cells, Annotator::Options options = {}) {
    Result start = run(cells, false, options);
    Result late = run(cells, true, options);
    EXPECT_EQ(start.good, late.good);
    EXPECT_EQ(start.messages, late.messages);
    EXPECT_EQ(start.log, late.log);
    auto same = [](const auto &a, const auto &b) {
      ASSERT_EQ(a.size(), b.size());
      for (auto &[row, timing] : a) {
        EXPECT_EQ(timing.delays, b.at(row).delays);
        EXPECT_EQ(timing.reject, b.at(row).reject);
        EXPECT_EQ(timing.error, b.at(row).error);
        EXPECT_EQ(timing.limits, b.at(row).limits);
      }
    };
    same(start.state.paths, late.state.paths);
    same(start.state.ports, late.state.ports);
    EXPECT_EQ(start.state.specparams, late.state.specparams);
    return start;
  }
};

std::string cell(std::string_view type, std::string_view instance,
                 std::string_view body) {
  return "(CELL (CELLTYPE \"" + std::string(type) + "\") (INSTANCE " +
         std::string(instance) + ")\n" + std::string(body) + ")\n";
}
std::string absolute(std::string_view records) {
  return "(DELAY (ABSOLUTE " + std::string(records) + "))";
}
std::string increment(std::string_view records) {
  return "(DELAY (INCREMENT " + std::string(records) + "))";
}
AnnotatedTiming::Bank all(int64_t value) {
  AnnotatedTiming::Bank bank;
  bank.fill(value);
  return bank;
}

TEST(SDFTableTest, TextKeepsEachField) {
  Design design;
  uint32_t inner = design.instance("top.\\a.b .g[1].u", "inv", 10 * ps);
  uint32_t row = design.path(inner, {"a b", "[3:0]"}, {"y", ""}, 5);
  design.table.paths[row].guard = "id:m\tvalue:1\nbinary:==";
  design.table.paths[row].condition = 1;
  design.table.paths[row].delays = {"p0", "b+\np0\np1"};
  design.table.paths[row].registrations = {4, 7};
  design.specparam(inner, "T", LabelValue::makeReal(0.1));
  uint32_t port = design.port(inner, "a");
  design.table.ports[port].sources = {{port, true}};
  design.table.loads = {{port, Table::none, "f:1:2"}};
  design.table.calls = {{inner, 2, 0, "1.5", true, {port}}};
  const std::string text = design.table.encode();
  auto copy = Table::decode(text);
  ASSERT_TRUE(copy);
  EXPECT_EQ(copy->encode(), text);
  EXPECT_EQ(copy->paths[0].guard, design.table.paths[0].guard);
  EXPECT_EQ(copy->calls[0].factor, "1.5");
  // No prefix of the text is a table, nor text with more behind it.
  for (size_t size = 0; size != text.size(); ++size)
    EXPECT_FALSE(Table::decode(std::string_view(text).substr(0, size)));
  EXPECT_FALSE(Table::decode(text + " "));
  design.table.paths[0].instance = 9;
  EXPECT_FALSE(Table::decode(design.table.encode()));
}

TEST(SDFAnnotatorTest, MinimumIncrementAndOmittedFields) {
  Design design;
  design.table.precisionFs = design.table.instances[0].precisionFs = 1;
  design.path(0, {"a", ""}, {"y", ""}, 8);
  // 32.3, 32.7. Each number is INT64_MIN fs. Only the empty fields
  // keep their old value.
  Result result =
      design.both(cell("top", "",
                       increment("(IOPATH a y (-9223372036854.775808)"
                                 " (() (-9223372036854.775808)"
                                 " (-9223372036854.775808)))")));
  ASSERT_TRUE(result.good);
  const auto &path = result.state.paths.at(0);
  EXPECT_EQ(path.delays[0], 0);
  EXPECT_EQ(path.delays[1], 8);
  EXPECT_EQ(path.delays[10], 8);
  EXPECT_EQ(path.reject, all(0));
  EXPECT_EQ(path.error, all(0));
}

TEST(SDFAnnotatorTest, RejectWholeFileForInvalidCell) {
  Design design;
  design.path(0, {"a", ""}, {"y", ""}, 8);
  std::string first = cell("top", "", absolute("(IOPATH a y (3))"));
  for (const char *body :
       {"", "(INSTANCE foo bar)", "(INSTANCE (u))", "(INSTANCE a.)",
        "(INSTANCE a[*])", "(INSTANCE a/*x)", "(INSTANCE) (INSTANCE u)",
        "(INSTANCE) (DELAAY)", "(INSTANCE) stray"}) {
    SCOPED_TRACE(body);
    Result result =
        design.both(first + "(CELL (CELLTYPE \"top\") " + body + ")");
    EXPECT_FALSE(result.good);
    EXPECT_TRUE(result.state.paths.empty());
  }
}

TEST(SDFAnnotatorTest, RetainEscapesAndTripleTokens) {
  Design design;
  auto row = design.instance("top.\\u(x) ", "inv");
  design.path(row, {"a", ""}, {"y", ""}, ns);
  auto file = [&](std::string value) {
    return design.both(
        cell("inv", "u\\(x\\)",
             absolute("(IOPATH a y (RETAIN (2)) (" + value + "))")));
  };
  auto result = file("1 :/* typical */ 6 : 8");
  ASSERT_TRUE(result.good);
  EXPECT_EQ(result.state.paths.at(0).delays, all(6 * ns));
  EXPECT_FALSE(file("::").good);
  EXPECT_FALSE(file("1 2 : 3 : 4").good);
}

TEST(SDFAnnotatorTest, BareHeaderAndLabelTriples) {
  Design design;
  design.specparam(0, "D", integer(1));
  auto result = design.both(
      "(VOLTAGE 0.9 : 1.0 : 1.1) (TEMPERATURE -40: /* typ */ 25 :125)" +
      cell("top", "", "(LABEL (ABSOLUTE (D 1 :/* typ */ 6 : 8)))"));
  ASSERT_TRUE(result.good);
  EXPECT_EQ(result.state.specparams.at(0), integer(6));
}

TEST(SDFAnnotatorTest, OverlappingPortSelections) {
  Design design;
  auto port = design.port(0, "a");
  for (int i = 0; i < 3; ++i)
    design.port(0, "");
  design.table.selections = {
      {port, "", 1, 3}, {port, "[1:0]", 1, 2}, {port, "[1]", 2, 2}};
  auto result =
      design.both(cell("top", "",
                       absolute("(PORT a (1)) (NETDELAY a[1:0] (3))") +
                           increment("(PORT a[1] (2))")));
  ASSERT_TRUE(result.good);
  EXPECT_EQ(result.state.ports.at(1).delays, all(3 * ns));
  EXPECT_EQ(result.state.ports.at(2).delays, all(5 * ns));
  EXPECT_EQ(result.state.ports.at(3).delays, all(ns));
}

TEST(SDFAnnotatorTest, InstancesOfACell) {
  Design design;
  std::vector<uint32_t> rows;
  for (const char *path : {"top.u", "top.g[1].u", "top.arr[2]", "top.\\x/y ",
                           "top.\\p.q ", "top.u.inner"})
    rows.push_back(
        design.path(design.instance(path, "inv"), {"a", ""}, {"y", ""}, 1));
  const std::string delay = absolute("(IOPATH a y (3))");
  auto changed = [&](std::string_view instance) {
    Result result = design.both(cell("inv", instance, delay));
    std::string list;
    for (auto &[row, timing] : result.state.paths)
      list += std::to_string(row);
    return list + (result.messages.empty() ? "" : "!");
  };
  EXPECT_EQ(changed("u"), "0");
  EXPECT_EQ(changed("g[1]/u"), "1");
  EXPECT_EQ(changed("g[1].u"), "1");
  EXPECT_EQ(changed("arr[2]"), "2");
  EXPECT_EQ(changed("x\\/y"), "3");
  EXPECT_EQ(changed("p\\.q"), "4");
  EXPECT_EQ(changed("top.u"), "0");
  EXPECT_EQ(changed("*"), "012345");
  EXPECT_EQ(changed("missing"), "!");
  EXPECT_EQ(changed(""), "!");
}

TEST(SDFAnnotatorTest, SelectsAreAsWritten) {
  // 32.4.1: a[4:4] is not a[4].
  Design design;
  uint32_t u = design.instance("top.u", "inv");
  design.path(u, {"a", "[4]"}, {"y", ""}, 1);
  design.path(u, {"a", "[4:4]"}, {"y", ""}, 1);
  design.path(u, {"a", ""}, {"y", ""}, 1);
  design.path(u, {"a[4]", ""}, {"y", ""}, 1);
  auto changed = [&](std::string_view port) {
    Result result = design.both(
        cell("inv", "u", absolute("(IOPATH " + std::string(port) + " y (3))")));
    EXPECT_LE(result.state.paths.size(), 1u);
    return result.state.paths.empty() ? -1
                                      : int(result.state.paths.begin()->first);
  };
  EXPECT_EQ(changed("a[4]"), 0);
  EXPECT_EQ(changed("a[4:4]"), 1);
  EXPECT_EQ(changed("a"), 2);
  EXPECT_EQ(changed("a\\[4\\]"), 3);
  EXPECT_EQ(changed("a[3]"), -1);
}

TEST(SDFAnnotatorTest, AbsoluteThenIncrement) {
  Design design;
  design.path(design.instance("top.u", "inv"), {"a", ""}, {"y", ""}, 9 * ps);
  auto delays = [&](std::string_view body) {
    Result result = design.both(cell("inv", "u", body));
    EXPECT_TRUE(result.good);
    EXPECT_TRUE(result.messages.empty());
    return result.state.paths.at(0);
  };
  EXPECT_EQ(delays(absolute("(IOPATH a y (3))")).delays, all(3 * ns));
  EXPECT_EQ(
      delays(absolute("(IOPATH a y (3))") + increment("(IOPATH a y (0.5))"))
          .delays,
      all(3'500'000));
  // A delay does not become negative (30.5.1).
  AnnotatedTiming timing = delays(increment("(IOPATH a y (-1))"));
  EXPECT_EQ(timing.delays, all(0));
  EXPECT_EQ(timing.reject, all(0));
  // An empty value keeps the old one (32.3).
  timing = delays(absolute("(IOPATH a y (3) ())"));
  EXPECT_EQ(timing.delays[0], int64_t(3 * ns));
  EXPECT_EQ(timing.delays[1], int64_t(9 * ps));
}

TEST(SDFAnnotatorTest, IncrementsExpandBeforeTheAddition) {
  // Table 32-4 with a step of 1 fs: -1 is an increment like any other.
  Design design;
  design.path(design.instance("top.u", "inv", 1), {"a", ""}, {"y", ""}, 100);
  Result result = design.both(cell(
      "inv", "u",
      increment("(IOPATH a y (-0.000001) (0.000002) (-0.000003) (0.000004) "
                "(-0.000005) (0.000006))")));
  ASSERT_TRUE(result.good);
  const AnnotatedTiming::Bank expected{99, 102, 97, 104, 95, 106,
                                       97, 104, 95, 106, 97, 104};
  EXPECT_EQ(result.state.paths.at(0).delays, expected);
  EXPECT_EQ(result.state.paths.at(0).reject, expected);
}

TEST(SDFAnnotatorTest, HugeExponents) {
  Design design;
  design.path(design.instance("top.u", "inv"), {"a", ""}, {"y", ""}, 9 * ps);
  const std::string digits(4000, '9');
  Result result = design.both(
      cell("inv", "u", absolute("(IOPATH a y (1e-" + digits + "))")));
  ASSERT_TRUE(result.good);
  EXPECT_EQ(result.state.paths.at(0).delays, all(0));
  result = design.both(
      cell("inv", "u", absolute("(IOPATH a y (1e" + digits + "))")));
  EXPECT_FALSE(result.good);
  ASSERT_EQ(result.messages.size(), 1u);
  EXPECT_NE(result.messages[0].find("this SDF delay is too large"),
            std::string::npos);
}

TEST(SDFAnnotatorTest, CornersAndFactors) {
  Design design;
  design.path(design.instance("top.u", "inv"), {"a", ""}, {"y", ""}, 0);
  Annotator::Options options;
  options.call.corner = options.call.sourceCorner = 2;
  options.call.factor = "1.5";
  Result result = design.both(
      cell("inv", "u", absolute("(IOPATH a y (1:2:3) (::5))")), options);
  EXPECT_EQ(result.state.paths.at(0).delays[0], 4'500'000);
  EXPECT_EQ(result.state.paths.at(0).delays[1], 7'500'000);
}

TEST(SDFAnnotatorTest, PrecisionOfTheInstance) {
  // 3.14.1: 1.26 ns in a module with a precision of 100 ps.
  Design design;
  design.path(design.instance("top.u", "inv", 100 * ps), {"a", ""}, {"y", ""},
              0);
  uint32_t v = design.instance("top.v", "inv", ps);
  design.port(v, "a");
  Result result =
      design.both(cell("inv", "u", absolute("(IOPATH a y (1.26))")));
  EXPECT_EQ(result.state.paths.at(0).delays, all(1'300'000));
  // The scope of the CELL is not the module of the load.
  design.table.instances[0].precisionFs = 100 * ps;
  result = design.both(cell("top", "", absolute("(PORT v/a (1.26))")));
  EXPECT_EQ(result.state.ports.at(0).delays, all(1'260'000));
}

TEST(SDFAnnotatorTest, PulseLimits) {
  Design design;
  design.path(design.instance("top.u", "inv"), {"a", ""}, {"y", ""}, 10 * ns);
  auto timing = [&](std::string_view body) {
    return design.both(cell("inv", "u", body)).state.paths.at(0);
  };
  // PATHPULSE can stand directly in DELAY; a limit is at most the delay.
  AnnotatedTiming now = timing("(DELAY (PATHPULSE a y (2) (30)))");
  EXPECT_EQ(now.reject, all(2 * ns));
  EXPECT_EQ(now.error, all(10 * ns));
  now = timing("(DELAY (PATHPULSEPERCENT a y (25) (50)))");
  EXPECT_EQ(now.reject, all(2'500'000));
  EXPECT_EQ(now.error, all(5 * ns));
  now = timing(absolute("(IOPATH a y ((8) (1) (2)))"));
  EXPECT_EQ(now.delays, all(8 * ns));
  EXPECT_EQ(now.reject, all(1 * ns));
  EXPECT_EQ(now.error, all(2 * ns));
  Result bad =
      design.both(cell("inv", "u", absolute("(IOPATH a y ((8) (3) (2)))")));
  EXPECT_FALSE(bad.good);
  design.table.rejectPercent = 20;
  design.table.errorPercent = 40;
  now = timing(absolute("(IOPATH a y (8))"));
  EXPECT_EQ(now.reject, all(1'600'000));
  EXPECT_EQ(now.error, all(3'200'000));
}

TEST(SDFAnnotatorTest, ConditionalPaths) {
  Design design;
  uint32_t u = design.instance("top.u", "inv");
  auto guard = [](std::string_view text) {
    return PathCondition::sourceText(text, [](auto) { return std::string(); });
  };
  for (int i = 0; i != 3; ++i)
    design.path(u, {"a", ""}, {"y", ""}, 0);
  design.table.paths[0].condition = 1;
  design.table.paths[0].guard = guard("m == 2'b01");
  design.table.paths[1].condition = 1;
  design.table.paths[1].guard = guard("m == 2'b1x");
  design.table.paths[2].condition = 2;
  auto changed = [&](std::string_view record) {
    std::string list;
    Result result = design.both(cell("inv", "u", absolute(record)));
    for (auto &[row, timing] : result.state.paths)
      list += std::to_string(row);
    for (const std::string &message : result.messages)
      list += message;
    return list;
  };
  EXPECT_EQ(changed("(COND m==1 (IOPATH a y (3)))"), "0");
  EXPECT_EQ(changed("(COND m == 2 'b 1x (IOPATH a y (3)))"), "1");
  EXPECT_EQ(changed("(CONDELSE (IOPATH a y (3)))"), "2");
  EXPECT_EQ(changed("(IOPATH a y (3))"), "012");
  EXPECT_EQ(changed("(COND m==3 (IOPATH a y (3)))"),
            "3: warning: this SDF condition matches no module path from 'a' to "
            "'y'");
}

TEST(SDFAnnotatorTest, LabelsChangeWhatDependsOnThem) {
  Design design;
  uint32_t u = design.instance("top.u", "inv");
  design.specparam(u, "T", integer(4));
  design.specparam(u, "TWICE", integer(8), "b*\np0\ni32,s,2");
  design.specparam(u, "R", LabelValue::makeReal(1.5));
  uint32_t row = design.path(u, {"a", ""}, {"y", ""}, 0);
  design.table.paths[row].delays = {"p1", "p2"};
  design.pathTimes[row].delays.fill(8 * ns);
  const std::string label = "(LABEL (ABSOLUTE (T 5)))";
  Result result = design.both(cell("inv", "u", label));
  EXPECT_EQ(result.state.specparams.at(1)->encode(), "i32,s,a");
  EXPECT_EQ(result.state.paths.at(row).delays[0], int64_t(10 * ns));
  EXPECT_EQ(result.state.paths.at(row).reject[0], int64_t(10 * ns));
  result = design.both(cell("inv", "u", "(LABEL (INCREMENT (R 0.25)))"));
  EXPECT_EQ(result.state.paths.at(row).delays[1], 1'750'000);
  // The later record wins, in the order of the file (32.5).
  const std::string delay = absolute("(IOPATH a y (1))");
  EXPECT_EQ(design.both(cell("inv", "u", label + delay))
                .state.paths.at(row)
                .delays[0],
            int64_t(ns));
  EXPECT_EQ(design.both(cell("inv", "u", delay + label))
                .state.paths.at(row)
                .delays[0],
            int64_t(10 * ns));
  // A limit of the file stays when a LABEL changes the delay.
  result =
      design.both(cell("inv", "u", "(DELAY (PATHPULSE a y (1) (2)))" + label));
  EXPECT_EQ(result.state.paths.at(row).reject, all(ns));
  EXPECT_EQ(result.state.paths.at(row).error, all(2 * ns));
}

TEST(SDFAnnotatorTest, LabelsOfWideSpecparams) {
  for (unsigned width : {64u, 65u, 129u, 200u}) {
    Design design;
    uint32_t u = design.instance("top.u", "inv");
    design.specparam(u, "T", integer(4, width, false));
    uint32_t row = design.path(u, {"a", ""}, {"y", ""}, 0);
    design.table.paths[row].delays = {"p0"};
    Result result = design.both(cell("inv", "u", "(LABEL (INCREMENT (T 3)))"));
    ASSERT_TRUE(result.good) << width;
    EXPECT_EQ(result.state.paths.at(row).delays, all(7 * ns));
  }
}

TEST(SDFAnnotatorTest, FixedSpecparamOnlyDuringSimulation) {
  Design design;
  uint32_t u = design.instance("top.u", "inv");
  design.specparam(u, "CAP", integer(4));
  design.table.specparams[0].fixed = true;
  const std::string file = cell("inv", "u", "(LABEL (ABSOLUTE (CAP 5)))");
  EXPECT_TRUE(design.run(file, false).good);
  Result late = design.run(file, true);
  EXPECT_FALSE(late.good);
  ASSERT_EQ(late.messages.size(), 1u);
  EXPECT_NE(late.messages[0].find("error: SDF LABEL cannot change specparam "
                                  "'CAP' during simulation"),
            std::string::npos);
}

TEST(SDFAnnotatorTest, SpecparamsWithoutAKnownValue) {
  // The evaluator can't compute the second specparam. Any part of the design
  // can read it at the start; later only path delays do.
  Design design;
  uint32_t u = design.instance("top.u", "inv");
  design.specparam(u, "A", integer(3));
  design.specparam(u, "B", integer(4), "x1\np0");
  const std::string file = cell("inv", "u", "(LABEL (ABSOLUTE (A 9)))");
  Result start = design.run(file, false);
  EXPECT_FALSE(start.good);
  ASSERT_EQ(start.messages.size(), 1u);
  EXPECT_NE(start.messages[0].find(
                "specparam 'B' has no known value after this SDF LABEL"),
            std::string::npos);
  EXPECT_TRUE(design.run(file, true).good);
  design.path(u, {"a", ""}, {"y", ""}, 0);
  design.table.paths[0].delays = {"p1"};
  EXPECT_FALSE(design.run(file, true).good);
}

TEST(SDFAnnotatorTest, ReuseIndexWithSeparateChanges) {
  Design design;
  design.specparam(0, "A", integer(3));
  design.specparam(0, "B", integer(5));
  design.path(0, {"a", ""}, {"y", ""}, ns);
  design.table.paths[0].delays = {"b+\np0\np1"};
  AnnotationIndex index(design.table);
  AnnotationState previous;
  previous.specparams[0] = integer(7);
  previous.specparams[1] = integer(9);
  Annotator::Options options;
  options.previous = &previous;
  options.late = true;
  options.call.sourceCorner = 1;
  RecordFile file;
  file.scaleFs = ns;
  RecordCell &target = file.cells.emplace_back();
  target.type = "top";
  Record &label = target.records.emplace_back();
  label.kind = Record::Kind::Label;
  label.name = "A";
  label.increment = true;
  label.values.emplace_back().members[1] = parseDecimal("2");
  for (int n = 1; n <= 2; ++n) {
    AnnotationState changes;
    Annotator annotator(index, changes, design, {});
    ASSERT_TRUE(annotator.annotate(file, options));
    EXPECT_EQ(changes.specparams.size(), 1u);
    EXPECT_EQ(changes.paths.at(0).delays, all((16 + 2 * n) * ns));
    previous.specparams[0] = changes.specparams.at(0);
  }
}

TEST(SDFAnnotatorTest, LoadsByTheOutsideName) {
  Design design;
  uint32_t u = design.instance("top.g[0].u", "inv");
  uint32_t v = design.instance("top.g[0].v", "inv");
  uint32_t in = design.port(u, "outside");
  uint32_t out = design.port(v, "q", Table::Port::Output);
  auto run = [&](std::string_view record, bool late = false) {
    return design.run(cell("top", "", absolute(record)), late);
  };
  Result result = design.both(
      cell("top", "", absolute("(INTERCONNECT g[0]/v/q g[0].u.outside (2))")));
  EXPECT_EQ(result.state.ports.at(in).delays, all(2 * ns));
  ASSERT_EQ(result.state.loads.size(), 1u);
  EXPECT_EQ(result.state.loads[0].source, out);
  EXPECT_EQ(result.state.loads[0].position, "dir/x.sdf:3:18");
  // 32.4.4: a delay without its source holds for all sources.
  result = design.both(
      cell("top", "", absolute("(INTERCONNECT nothing g[0].u.outside (2))")));
  EXPECT_TRUE(result.good);
  EXPECT_EQ(result.state.ports.at(in).delays, all(2 * ns));
  EXPECT_EQ(result.messages.size(), 1u);
  result = design.both(cell("top", "", absolute("(PORT g[0].u.inside (2))")));
  EXPECT_TRUE(result.state.ports.empty());
  EXPECT_EQ(result.messages.size(), 1u);
  // The file was not known.
  for (auto &port : design.table.ports)
    port.separate = false;
  EXPECT_TRUE(run("(PORT g[0].u.outside (2))").good);
  result = run("(PORT g[0].u.outside (2))", true);
  EXPECT_FALSE(result.good);
  EXPECT_EQ(result.messages[0],
            "3: error: SDF delays port "
            "'top.g[0].u.outside', but the file could not be read when the "
            "design was compiled");
  Annotator::Options collect;
  collect.collectPorts = true;
  result = design.run(
      cell("top", "",
           absolute("(PORT g[0].u.outside (2))") + "(LABEL (ABSOLUTE (T 1)))"),
      false, collect);
  EXPECT_EQ(result.ports, std::set<uint32_t>{in});
  EXPECT_TRUE(result.state.ports.empty());
}

TEST(SDFAnnotatorTest, SourcesOfALoad) {
  Table table;
  table.instances = {{"top", "top", ns, ps}};
  for (const char *name : {"load", "one", "two", "outer"}) {
    table.ports.emplace_back().name = name;
    table.ports.back().delayed = false;
  }
  table.ports[0].delayed = true;
  table.ports[0].outer = {3};
  auto check = [&](uint32_t source) {
    std::string list;
    checkLoads(table, {{0, source, "f:1:1"}},
               [&](AnnotationSeverity severity, const std::string &,
                   const std::string &) {
                 list += std::to_string(static_cast<int>(severity));
               });
    return list;
  };
  EXPECT_EQ(check(Table::none), "");
  EXPECT_EQ(check(1), "0");
  table.ports[0].sources = {{1, true}};
  EXPECT_EQ(check(1), "");
  table.ports[0].sources = {{1, false}, {2, false}};
  EXPECT_EQ(check(1), "1");
  EXPECT_EQ(check(Table::none), "");
  table.ports[3].delayed = true;
  EXPECT_EQ(check(Table::none), "1");
}

TEST(SDFAnnotatorTest, TimingChecksOnlyAtTheStart) {
  Design design;
  uint32_t u = design.instance("top.u", "ff");
  Table::Check &check = design.table.checks.emplace_back();
  check.instance = u;
  check.kind = Table::Check::Kind::SetupHold;
  check.events.resize(2);
  check.events[0].terminal.name = "clk";
  check.events[0].transitions = 0x23;
  check.events[1].terminal.name = "d";
  const std::string file =
      cell("ff", "u", "(TIMINGCHECK (SETUPHOLD d (posedge clk) (0.3) (-0.1)))");
  Result start = design.run(file, false);
  EXPECT_EQ(start.state.checks.at(0)[2], 300'000);
  EXPECT_EQ(start.state.checks.at(0)[3], -100'000);
  Result late = design.run(file, true);
  EXPECT_TRUE(late.good);
  EXPECT_EQ(late.messages,
            std::vector<std::string>{
                "3: warning: SDF SETUPHOLD cannot change a timing check during "
                "simulation"});
}

TEST(SDFRecordsTest, BadFiles) {
  Design design;
  design.path(design.instance("top.u", "inv"), {"a", ""}, {"y", ""}, 0);
  for (const char *record :
       {"(IOPATH a y (1) (2) (3) (4))", "(IOPATH a y (-1))",
        "(IOPATH a y (1:2))", "(IOPATH a y (1x))", "(IOPATH a (posedge y) (1))",
        "(IOPATH a[b] y (1))", "(COND (IOPATH a y (1)))", "(IOPATH a y ((1)))",
        "(IOPATH a y ((1) (1) (1) (1)))", "(COND m == (IOPATH a y (1)))",
        "(PORT a)", "(IOPATH a y)"}) {
    Result result = design.both(cell("inv", "u", absolute(record)));
    EXPECT_FALSE(result.good) << record;
    EXPECT_FALSE(result.messages.empty()) << record;
    EXPECT_TRUE(result.state.paths.empty()) << record;
  }
}

} // namespace
