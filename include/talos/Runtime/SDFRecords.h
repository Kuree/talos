//===- SDFRecords.h - The records of an SDF file ---------------*- C++ -*-===//
//
// The one reader of SDF records. It turns the lists of a file (SDFSyntax.h)
// into cells with typed records and checks their form. The compiler and the
// runtime both use it, so it needs neither LLVM nor the runtime.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_SDFRECORDS_H
#define TALOS_RUNTIME_SDFRECORDS_H

#include "talos/Runtime/SDFCondition.h"
#include "talos/Runtime/SDFDecimal.h"
#include "talos/Runtime/SDFSyntax.h"
#include "talos/Runtime/TimingPathDelays.h"

#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace talos::sdf {

struct Position {
  unsigned line = 1, column = 1;
};

/// A delay or limit: one number, a min:typ:max triple with possible empty
/// members, or nothing.
struct RecordValue {
  bool triple = false;
  /// A single number is the middle member.
  std::array<std::optional<ExactDecimal>, 3> members;
  std::array<std::string, 3> spellings;

  const std::optional<ExactDecimal> &at(unsigned corner) const {
    return members[triple ? corner : 1];
  }
};

enum class RecordEdge {
  None,
  Posedge,
  Negedge,
  ZeroOne,
  OneZero,
  ZeroZ,
  ZOne,
  OneZ,
  ZZero
};

struct RecordPort {
  /// As in the file, with its escapes and hierarchy.
  std::string name;
  /// "[3]" or "[7:4]", or empty.
  std::string select;
  RecordEdge edge = RecordEdge::None;
};

enum class CheckKind {
  Setup,
  Hold,
  SetupHold,
  Recovery,
  Removal,
  Recrem,
  Skew,
  BidirectSkew,
  Period,
  Width,
  NoChange
};

struct RecordEvent {
  RecordPort port;
  PathCondition::Expression condition;
};

/// A TIMINGCHECK record (IEEE 1800-2023 32.4.2).
struct RecordCheck {
  CheckKind kind = CheckKind::Setup;
  std::vector<RecordEvent> events;
  /// The conditions of SCOND and CCOND.
  PathCondition::Expression timestamp, timecheck;
};

struct Record {
  enum class Kind {
    IOPath,
    Cond,
    CondElse,
    Device,
    Port,
    NetDelay,
    Interconnect,
    PathPulse,
    PathPulsePercent,
    Label,
    TimingCheck,
    Unsupported
  } kind = Kind::Unsupported;
  Position at;
  bool increment = false;
  /// The ports of a path; for an interconnect its source and its load. A record
  /// that holds for all paths, or for all sources, has none.
  std::optional<RecordPort> input, output;
  PathCondition::Expression condition;
  /// The delays, the reject and error limits of PATHPULSE, the limits of a
  /// timing check, or the value of a LABEL.
  std::vector<RecordValue> values;
  /// The limits of the delays that `explicitLimits` marks.
  std::vector<RecordValue> reject, error;
  uint16_t explicitLimits = 0;
  /// The keyword of the record, or the name of a LABEL.
  std::string name;
  std::unique_ptr<RecordCheck> check;

  bool isLoad() const {
    return kind == Kind::Port || kind == Kind::NetDelay ||
           kind == Kind::Interconnect;
  }
  bool isPulse() const {
    return kind == Kind::PathPulse || kind == Kind::PathPulsePercent;
  }
};

struct RecordCell {
  Position at;
  std::string type;
  /// As in the file; empty for the module that is annotated.
  std::string instance;
  bool wildcard = false;
  std::vector<Record> records;
};

struct RecordHeader {
  Position at;
  std::string name;
  std::string text;
  std::optional<RecordValue> value;
};

struct RecordFile {
  std::string version;
  /// The headers without a meaning for annotation.
  std::vector<RecordHeader> headers;
  std::optional<char> divider;
  std::string scaleAmount, scaleUnit;
  uint64_t scaleFs = 0;
  std::vector<RecordCell> cells;

  char separator() const { return divider.value_or('/'); }

  /// The number of cells, records and values, for a limit on memory.
  uint64_t size() const {
    uint64_t count = 1 + cells.size();
    for (const RecordCell &cell : cells)
      for (const Record &record : cell.records)
        count += 1 + record.values.size() + record.reject.size() +
                 record.error.size();
    return count;
  }
};

/// `form` without a "\" before each character that it escapes; empty if a "\"
/// is the last character.
inline std::string unescapeName(std::string_view form) {
  std::string name;
  for (size_t i = 0; i < form.size(); ++i) {
    if (form[i] == '\\' && ++i == form.size())
      return {};
    name.push_back(form[i]);
  }
  return name;
}

/// The path of an instance as SystemVerilog writes it: `.` between the names,
/// and an escaped identifier (IEEE 1800-2023 5.6.1) where a name needs one.
/// IEEE 1497-2001 3.2.5, 3.2.7 and 3.2.8 tell escapes from indices and from the
/// hierarchy divider. A `.` separates names with each divider.
inline std::optional<std::string> normalizeInstance(std::string_view path,
                                                    char divider) {
  std::string result;
  while (!path.empty()) {
    std::string name;
    size_t end = 0, indices = std::string_view::npos;
    for (; end < path.size() && path[end] != divider && path[end] != '.';
         ++end) {
      char value = path[end];
      if (value == '\\') {
        if (indices != std::string_view::npos || ++end == path.size())
          return std::nullopt;
        value = path[end];
      } else if (value == '[') {
        if (indices == std::string_view::npos)
          indices = end;
        ++end;
        if (end < path.size() && path[end] == '-')
          ++end;
        size_t first = end;
        while (end < path.size() && path[end] >= '0' && path[end] <= '9')
          ++end;
        if (end == first || end == path.size() || path[end] != ']')
          return std::nullopt;
      } else if (indices != std::string_view::npos || value == '*' ||
                 value == ']' || value == '/') {
        return std::nullopt;
      }
      if (indices == std::string_view::npos)
        name.push_back(value);
    }
    if (name.empty() || end + 1 == path.size())
      return std::nullopt;
    auto isWord = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
    bool escaped = !isWord(name.front()) ||
                   std::isdigit(static_cast<unsigned char>(name.front()));
    for (char c : name)
      escaped |= !isWord(c) && (c != '$' || &c == name.data());
    if (!result.empty())
      result.push_back('.');
    if (escaped)
      result.push_back('\\');
    result += name;
    if (escaped)
      result.push_back(' ');
    if (indices != std::string_view::npos)
      result.append(path.substr(indices, end - indices));
    path.remove_prefix(std::min(end + 1, path.size()));
  }
  return result;
}

class RecordReader {
  using Node = syntax::SDFNode;
  using Text = std::string_view;

public:
  using Diagnostic = std::function<void(Position, std::string_view)>;

  explicit RecordReader(Diagnostic diagnostic)
      : diagnostic(std::move(diagnostic)) {}

  /// The records of a DELAYFILE, or none after an error.
  std::optional<RecordFile> read(const Node &root) {
    if (!isForm(root, "DELAYFILE")) {
      error(root, "an SDF file must contain one DELAYFILE");
      return std::nullopt;
    }
    for (const Node &entry : root.children) {
      if (&entry == &root.children.front())
        continue;
      if (isForm(entry, "CELL"))
        readCell(entry);
      else if (!readHeader(entry) && !isForm(entry, "TIMINGENV"))
        error(entry, "unknown or misplaced entry in the DELAYFILE");
    }
    if (!seen.count("sdf_version"))
      error(root, "DELAYFILE needs an SDFVERSION header");
    if (failed)
      return std::nullopt;
    return std::move(file);
  }

private:
  static bool equals(Text text, Text keyword) {
    return text.size() == keyword.size() &&
           std::equal(text.begin(), text.end(), keyword.begin(),
                      [](unsigned char a, unsigned char b) {
                        return std::toupper(a) == std::toupper(b);
                      });
  }

  static bool isForm(const Node &node, Text keyword) {
    return node.kind == Node::Kind::List && !node.children.empty() &&
           node.children.front().kind == Node::Kind::Atom &&
           equals(node.children.front().text, keyword);
  }

  static std::string lower(Text text) {
    std::string result(text);
    for (char &c : result)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return result;
  }

  /// Reports an error; always false.
  bool error(const Node &node, std::string_view message) {
    failed = true;
    diagnostic({node.line, node.column}, message);
    return false;
  }

  bool readHeader(const Node &node) {
    auto single = [&](Text name) {
      if (seen.emplace(name).second)
        return true;
      return error(node, "duplicate " + std::string(name) + " header");
    };
    auto hasText = [&] {
      return node.children.size() == 2 &&
             node.children[1].kind != Node::Kind::List;
    };
    auto malformed = [&](Text name) {
      return error(node, "malformed " + std::string(name) + " header");
    };
    if (isForm(node, "SDFVERSION")) {
      if (!single("sdf_version"))
        return true;
      if (!hasText() || node.children[1].kind != Node::Kind::String ||
          node.children[1].text.empty())
        malformed("SDFVERSION");
      else
        file.version = node.children[1].text;
      return true;
    }
    if (isForm(node, "DIVIDER")) {
      if (!single("divider"))
        return true;
      if (!hasText() ||
          (node.children[1].text != "/" && node.children[1].text != "."))
        error(node, "DIVIDER must be '.' or '/'");
      else
        file.divider = node.children[1].text.front();
      return true;
    }
    if (isForm(node, "TIMESCALE")) {
      if (single("timescale"))
        readTimescale(node);
      return true;
    }
    for (Text name : {"DESIGN", "DATE", "VENDOR", "PROGRAM", "VERSION",
                      "PROCESS", "VOLTAGE", "TEMPERATURE"}) {
      if (!isForm(node, name))
        continue;
      RecordHeader header{{node.line, node.column},
                          name == "VERSION" ? "program_version" : lower(name),
                          {},
                          {}};
      if (!single(header.name))
        return true;
      if (name == "VOLTAGE" || name == "TEMPERATURE") {
        header.value.emplace();
        if (node.children.size() < 2)
          malformed(name);
        else
          readNamedValue(node, *header.value, /*negative=*/true);
      } else if (!hasText()) {
        malformed(name);
      } else {
        header.text = node.children[1].text;
      }
      file.headers.push_back(std::move(header));
      return true;
    }
    return false;
  }

  void readTimescale(const Node &node) {
    std::string text;
    if (node.children.size() == 2 || node.children.size() == 3)
      for (const Node &part : node.children)
        if (&part != &node.children.front())
          text += part.text;
    size_t split = text.find_last_of("0123456789.");
    split = split == std::string::npos ? 0 : split + 1;
    file.scaleAmount = text.substr(0, split);
    file.scaleUnit = lower(Text(text).substr(split));
    constexpr std::array<std::pair<Text, int>, 6> units = {
        {{"s", 15}, {"ms", 12}, {"us", 9}, {"ns", 6}, {"ps", 3}, {"fs", 0}}};
    auto amount = parseDecimal(file.scaleAmount);
    for (auto [unit, order] : units)
      if (amount && unit == file.scaleUnit) {
        if (amount->negative || amount->significand == "0") {
          error(node, "TIMESCALE amount must be positive");
          return;
        }
        auto scale = scaleDecimalExactlyToLimit(
            *amount, addDecimalOrder(amount->exponent10, order), UINT64_MAX);
        // The delays are decimal numbers of whole powers of ten.
        if (scale && powerOfTenOrder(*scale))
          file.scaleFs = *scale;
        else
          error(node, "TIMESCALE must be a power of ten from 1 fs");
        return;
      }
    error(node, "malformed TIMESCALE header");
  }

  /// Header and LABEL values can follow their name without parentheses.
  bool readNamedValue(const Node &entry, RecordValue &value, bool negative) {
    if (entry.children.size() == 2)
      return readValue(entry.children[1], value, negative);
    return readValue(entry, value, negative, /*start=*/1);
  }

  bool readValue(const Node &node, RecordValue &value, bool negative,
                 size_t start = 0) {
    std::string joined;
    Text text = node.text;
    if (node.kind == Node::Kind::List) {
      if (node.children.empty())
        return true;
      // Whitespace and comments may separate members from colons but
      // cannot join two numbers into one (IEEE 1497 3.2.3).
      for (size_t i = start; i < node.children.size(); ++i) {
        const Node &part = node.children[i];
        if (part.kind != Node::Kind::Atom ||
            (!joined.empty() && joined.back() != ':' && part.text[0] != ':'))
          return error(node, "an SDF value must be one number or min:typ:max");
        joined += part.text;
      }
      text = joined;
    } else if (node.kind != Node::Kind::Atom) {
      return error(node, "an SDF value must be one number or min:typ:max");
    }
    if (text == "::")
      return error(node, "an SDF min:typ:max triple needs at least one value");
    std::array<Text, 3> parts{Text(), text, Text()};
    if (size_t first = text.find(':'); first != Text::npos) {
      size_t second = text.find(':', first + 1);
      if (second == Text::npos || text.find(':', second + 1) != Text::npos)
        return error(node, "an SDF value must be one number or min:typ:max");
      value.triple = true;
      parts = {text.substr(0, first),
               text.substr(first + 1, second - first - 1),
               text.substr(second + 1)};
    }
    for (size_t i = 0; i != parts.size(); ++i) {
      if (parts[i].empty())
        continue;
      auto number = parseDecimal(parts[i]);
      if (!number)
        return error(node, "invalid SDF delay value");
      if (!negative && number->negative && number->significand != "0")
        return error(node, "a negative SDF delay needs INCREMENT");
      value.members[i] = std::move(*number);
      value.spellings[i] = parts[i];
    }
    return true;
  }

  bool readPort(const Node &node, RecordPort &port) {
    const Node *name = &node;
    if (node.kind == Node::Kind::List && node.children.size() == 2) {
      constexpr std::array<std::pair<Text, RecordEdge>, 8> edges = {
          {{"posedge", RecordEdge::Posedge},
           {"negedge", RecordEdge::Negedge},
           {"01", RecordEdge::ZeroOne},
           {"10", RecordEdge::OneZero},
           {"0z", RecordEdge::ZeroZ},
           {"z1", RecordEdge::ZOne},
           {"1z", RecordEdge::OneZ},
           {"z0", RecordEdge::ZZero}}};
      for (auto [spelling, edge] : edges)
        if (equals(node.children[0].text, spelling))
          port.edge = edge;
      if (port.edge == RecordEdge::None)
        return error(node, "unknown edge of an SDF port");
      name = &node.children[1];
    }
    if (name->kind != Node::Kind::Atom || name->text.empty())
      return error(node, "an SDF port must be a name with an optional edge");
    Text text = name->text;
    // The last select; escaped brackets belong to the name.
    size_t open = Text::npos;
    bool closed = false;
    for (size_t i = 0; i < text.size(); ++i) {
      closed = false;
      if (text[i] == '\\')
        ++i;
      else if (text[i] == '[')
        open = i;
      else if (text[i] == ']')
        closed = true;
      else if (Text("!~&|^=").find(text[i]) != Text::npos)
        return error(node, "an SDF port name cannot contain an operator");
    }
    if (closed && open != Text::npos) {
      port.select = "[";
      Text rest = text.substr(open + 1, text.size() - open - 2);
      for (bool more = true; more;) {
        size_t colon = rest.find(':');
        Text index = rest.substr(0, colon);
        int64_t number = 0;
        auto parsed =
            std::from_chars(index.data(), index.data() + index.size(), number);
        if (index.empty() || parsed.ec != std::errc() ||
            parsed.ptr != index.data() + index.size() ||
            (colon != Text::npos && port.select.size() > 1))
          return error(node, "a select of an SDF port needs constant integers");
        port.select += std::to_string(number);
        more = colon != Text::npos;
        if (more) {
          port.select.push_back(':');
          rest.remove_prefix(colon + 1);
        }
      }
      port.select.push_back(']');
      text = text.substr(0, open);
    }
    if (text.empty() || text.size() > maxName)
      return error(node, "invalid name of an SDF port");
    port.name = text;
    return true;
  }

  bool readCondition(const Node &node, size_t trailing,
                     PathCondition::Expression &condition) {
    condition = PathCondition::condition(node, trailing);
    return !condition.empty() || error(node, "invalid SDF condition");
  }

  void readCell(const Node &node) {
    RecordCell cell;
    cell.at = {node.line, node.column};
    const auto &args = node.children;
    if (args.size() < 2 || !isForm(args[1], "CELLTYPE") ||
        args[1].children.size() != 2 ||
        args[1].children[1].kind != Node::Kind::String ||
        args[1].children[1].text.empty()) {
      error(node, "SDF CELL needs a quoted CELLTYPE");
      return;
    }
    cell.type = args[1].children[1].text;
    if (args.size() < 3 || !isForm(args[2], "INSTANCE")) {
      error(node, "SDF CELL needs INSTANCE after CELLTYPE");
      return;
    }
    const Node &instance = args[2];
    if (instance.children.size() > 1) {
      const Node &name = instance.children[1];
      cell.wildcard = name.text == "*";
      if (instance.children.size() != 2 || name.kind != Node::Kind::Atom ||
          (!cell.wildcard && !normalizeInstance(name.text, file.separator()))) {
        error(instance, "SDF INSTANCE needs one path, '*' or no argument");
        return;
      }
      if (!cell.wildcard)
        cell.instance = name.text;
    }
    for (size_t i = 3; i < args.size(); ++i) {
      const Node &member = args[i];
      if (isForm(member, "DELAY"))
        readDelays(cell, member);
      else if (isForm(member, "TIMINGCHECK"))
        for (size_t i = 1; i < member.children.size(); ++i)
          readCheck(cell, member.children[i]);
      else if (isForm(member, "LABEL"))
        readLabels(cell, member);
      else if (isForm(member, "INSTANCE") || isForm(member, "CELLTYPE"))
        error(member,
              "duplicate " + member.children.front().text + " in SDF CELL");
      else if (!isForm(member, "TIMINGENV")) {
        // TIMINGENV is unrelated to SystemVerilog timing (32.3).
        if (member.children.empty())
          error(member, "expected an SDF CELL section");
        else
          error(member, "unknown SDF CELL section '" +
                            member.children.front().text.substr(0, 64) + "'");
      }
    }
    file.cells.push_back(std::move(cell));
  }

  Record &add(RecordCell &cell, const Node &node, Record::Kind kind) {
    Record &record = cell.records.emplace_back();
    record.kind = kind;
    record.at = {node.line, node.column};
    if (node.kind == Node::Kind::List && !node.children.empty())
      record.name = node.children.front().text;
    return record;
  }

  void readDelays(RecordCell &cell, const Node &section) {
    for (const Node &mode : section.children) {
      if (&mode == &section.children.front())
        continue;
      bool increment = isForm(mode, "INCREMENT");
      if (isForm(mode, "PATHPULSE") || isForm(mode, "PATHPULSEPERCENT"))
        readDelay(cell, mode, false);
      else if (!increment && !isForm(mode, "ABSOLUTE"))
        error(mode, "DELAY needs ABSOLUTE or INCREMENT records");
      else
        for (size_t i = 1; i < mode.children.size(); ++i)
          readDelay(cell, mode.children[i], increment);
    }
  }

  void readDelay(RecordCell &cell, const Node &node, bool increment) {
    using Kind = Record::Kind;
    constexpr std::array<std::pair<Text, Kind>, 9> kinds = {
        {{"IOPATH", Kind::IOPath},
         {"COND", Kind::Cond},
         {"CONDELSE", Kind::CondElse},
         {"DEVICE", Kind::Device},
         {"PORT", Kind::Port},
         {"NETDELAY", Kind::NetDelay},
         {"INTERCONNECT", Kind::Interconnect},
         {"PATHPULSE", Kind::PathPulse},
         {"PATHPULSEPERCENT", Kind::PathPulsePercent}}};
    if (node.kind != Node::Kind::List || node.children.empty() ||
        node.children.front().kind != Node::Kind::Atom) {
      error(node, "an SDF record must be a list with a keyword");
      return;
    }
    Kind kind = Kind::Unsupported;
    for (auto [keyword, value] : kinds)
      if (isForm(node, keyword))
        kind = value;
    Record &record = add(cell, node, kind);
    record.increment = increment;
    if (kind == Kind::Unsupported)
      return;
    const Node *item = &node;
    if (kind == Kind::Cond || kind == Kind::CondElse) {
      item = &node.children.back();
      if (!isForm(*item, "IOPATH") ||
          node.children.size() < (kind == Kind::Cond ? 3u : 2u) ||
          (kind == Kind::CondElse && node.children.size() != 2)) {
        error(node, kind == Kind::Cond
                        ? "SDF COND needs a condition and an IOPATH"
                        : "SDF CONDELSE needs one IOPATH");
        return;
      }
      if (kind == Kind::Cond &&
          !readCondition(node, /*trailing=*/1, record.condition))
        return;
    }
    const auto &args = item->children;
    size_t ports = 2;
    if (kind == Kind::Port || kind == Kind::NetDelay)
      ports = 1;
    else if (kind == Kind::Device)
      ports = args.size() > 2 && args[1].kind == Node::Kind::Atom ? 1 : 0;
    else if (record.isPulse() && args.size() < 4)
      ports = 0;
    if (args.size() < ports + 2) {
      error(node, "SDF " + record.name + " needs its ports and delay values");
      return;
    }
    if (ports == 2 && !readPort(args[1], record.input.emplace()))
      return;
    if (ports && !readPort(args[ports], record.output.emplace()))
      return;
    if ((record.output && record.output->edge != RecordEdge::None) ||
        (record.input && record.input->edge != RecordEdge::None &&
         (record.isPulse() || record.isLoad()))) {
      error(node, "only the input of an SDF path can have an edge");
      return;
    }
    if (record.isPulse()) {
      size_t count = args.size() - ports - 1;
      if (count > 2) {
        error(node, "an SDF pulse record needs one or two limits");
        return;
      }
      for (size_t i = 0; i != 2; ++i) {
        RecordValue &limit = record.values.emplace_back();
        if (!readValue(args[ports + 1 + std::min(i, count - 1)], limit, false))
          return;
        if (kind == Kind::PathPulsePercent)
          for (const auto &member : limit.members)
            if (member && !isPercentage(*member)) {
              error(node, "an SDF pulse percentage must be 0 to 100");
              return;
            }
      }
      return;
    }
    size_t first = ports + 1;
    if (isForm(*item, "IOPATH")) {
      // RETAIN precedes the propagation delays. Its values do not
      // annotate a SystemVerilog path (Table 32-1).
      while (first < args.size() && isForm(args[first], "RETAIN")) {
        const Node &retain = args[first++];
        Record ignored;
        ignored.increment = increment;
        readDelayValues(retain, retain.children, 1, ignored);
      }
    }
    readDelayValues(node, args, first, record);
  }

  static bool isPercentage(const ExactDecimal &value) {
    int64_t order = addDecimalOrder(
        value.exponent10, static_cast<int64_t>(value.significand.size()));
    return value.significand == "0" || order < 3 ||
           (order == 3 && value.significand == "1");
  }

  /// The delays of a path or an interconnect, each with its own pulse limits if
  /// the file gives them (IEEE 1800-2023 32.4.4, 32.7).
  void readDelayValues(const Node &node, const std::vector<Node> &args,
                       size_t first, Record &record) {
    if (!timing::isPathDelayCount(args.size() - first)) {
      error(node, "an SDF delay needs 1, 2, 3, 6 or 12 values");
      return;
    }
    for (size_t i = first; i != args.size(); ++i) {
      const auto &group = args[i].children;
      bool nested = !group.empty() && group.front().kind == Node::Kind::List;
      if (nested && (group.size() < 2 || group.size() > 3)) {
        error(args[i], "an SDF path delay takes one or two pulse limits");
        return;
      }
      RecordValue delay, reject, limit;
      if (!readValue(nested ? group[0] : args[i], delay, record.increment) ||
          (nested && (!readValue(group[1], reject, record.increment) ||
                      !readValue(group.back(), limit, record.increment))))
        return;
      if (nested)
        record.explicitLimits |= uint16_t(1u << (i - first));
      record.values.push_back(std::move(delay));
      record.reject.push_back(std::move(reject));
      record.error.push_back(std::move(limit));
    }
    if (!record.explicitLimits) {
      record.reject.clear();
      record.error.clear();
    }
  }

  void readCheck(RecordCell &cell, const Node &node) {
    struct Form {
      Text keyword;
      CheckKind kind;
      size_t events, limits;
    };
    constexpr std::array<Form, 11> forms = {
        {{"SETUP", CheckKind::Setup, 2, 1},
         {"HOLD", CheckKind::Hold, 2, 1},
         {"SETUPHOLD", CheckKind::SetupHold, 2, 2},
         {"RECOVERY", CheckKind::Recovery, 2, 1},
         {"REMOVAL", CheckKind::Removal, 2, 1},
         {"RECREM", CheckKind::Recrem, 2, 2},
         {"SKEW", CheckKind::Skew, 2, 1},
         {"BIDIRECTSKEW", CheckKind::BidirectSkew, 2, 2},
         {"PERIOD", CheckKind::Period, 1, 1},
         {"WIDTH", CheckKind::Width, 1, 1},
         {"NOCHANGE", CheckKind::NoChange, 2, 2}}};
    const Form *form = nullptr;
    for (const Form &candidate : forms)
      if (isForm(node, candidate.keyword))
        form = &candidate;
    if (!form) {
      error(node, "unknown TIMINGCHECK record");
      return;
    }
    Record &record = add(cell, node, Record::Kind::TimingCheck);
    record.check = std::make_unique<RecordCheck>();
    record.check->kind = form->kind;
    const size_t required = 1 + form->events + form->limits;
    bool valid = node.children.size() >= required;
    // A combined check can have (SCOND condition) and (CCOND condition) for
    // its timestamp and timecheck conditions.
    for (size_t i = required; valid && i < node.children.size(); ++i) {
      const Node &extra = node.children[i];
      bool stamp = isForm(extra, "SCOND");
      valid = (form->kind == CheckKind::SetupHold ||
               form->kind == CheckKind::Recrem) &&
              (stamp || isForm(extra, "CCOND")) && extra.children.size() > 1;
      if (valid && !readCondition(extra, /*trailing=*/0,
                                  stamp ? record.check->timestamp
                                        : record.check->timecheck))
        return;
    }
    if (!valid) {
      error(node, "wrong number of values in an SDF TIMINGCHECK record");
      return;
    }
    for (size_t i = 1; i <= form->events; ++i) {
      const Node &argument = node.children[i];
      RecordEvent &event = record.check->events.emplace_back();
      const Node *port = &argument;
      if (isForm(argument, "COND")) {
        // IEEE 1800-2023 32.4.2 writes (COND !mode (posedge clk)).
        if (argument.children.size() < 3) {
          error(argument, "SDF COND needs a condition and a port");
          return;
        }
        if (!readCondition(argument, /*trailing=*/1, event.condition))
          return;
        port = &argument.children.back();
      }
      if (!readPort(*port, event.port))
        return;
    }
    for (size_t i = 0; i != form->limits; ++i)
      if (!readValue(node.children[1 + form->events + i],
                     record.values.emplace_back(), /*negative=*/true))
        return;
  }

  void readLabels(RecordCell &cell, const Node &section) {
    for (const Node &mode : section.children) {
      if (&mode == &section.children.front())
        continue;
      bool increment = isForm(mode, "INCREMENT");
      if (!increment && !isForm(mode, "ABSOLUTE")) {
        error(mode, "LABEL needs ABSOLUTE or INCREMENT records");
        continue;
      }
      for (size_t i = 1; i < mode.children.size(); ++i) {
        const Node &node = mode.children[i];
        if (node.kind != Node::Kind::List || node.children.size() < 2 ||
            node.children[0].kind != Node::Kind::Atom) {
          error(node, "an SDF LABEL entry needs a name and a value");
          continue;
        }
        Record &record = add(cell, node, Record::Kind::Label);
        record.increment = increment;
        readNamedValue(node, record.values.emplace_back(), increment);
      }
    }
  }

  static constexpr size_t maxName = 16 * 1024;
  Diagnostic diagnostic;
  RecordFile file;
  std::set<std::string, std::less<>> seen;
  bool failed = false;
};

} // namespace talos::sdf

#endif
