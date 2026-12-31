//===- SDFRuntime.cpp - SDF annotation during simulation -----------------===//

#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/SDFAnnotationLog.h"
#include "talos/Runtime/SDFCondition.h"
#include "talos/Runtime/SDFDecimal.h"
#include "talos/Runtime/SDFRuntimeLayout.h"
#include "talos/Runtime/SDFSyntax.h"
#include "talos/Runtime/TimingPathDelays.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {
using namespace talos::sdf;
using syntax::SDFNode;

bool keyword(const SDFNode &node, std::string_view expected) {
  if (node.kind != SDFNode::Kind::Atom || node.text.size() != expected.size())
    return false;
  return std::equal(node.text.begin(), node.text.end(), expected.begin(),
                    [](unsigned char left, unsigned char right) {
                      return std::toupper(left) == std::toupper(right);
                    });
}

bool form(const SDFNode &node, std::string_view expected) {
  return node.kind == SDFNode::Kind::List && !node.children.empty() &&
         keyword(node.children.front(), expected);
}

class TableReader {
public:
  explicit TableReader(std::string_view bytes) : bytes(bytes) {}

  bool read(uint64_t &value) {
    if (bytes.size() < sizeof(value))
      return false;
    value = 0;
    for (unsigned index = 0; index != sizeof(value); ++index)
      value |= uint64_t(static_cast<uint8_t>(bytes[index])) << (8 * index);
    bytes.remove_prefix(sizeof(value));
    return true;
  }

  bool read(std::string_view &value) {
    uint64_t size;
    if (!read(size) || size > bytes.size())
      return false;
    value = bytes.substr(0, size);
    bytes.remove_prefix(size);
    return true;
  }

  bool empty() const { return bytes.empty(); }

private:
  std::string_view bytes;
};

std::optional<uint64_t> readTimescale(const SDFNode &node) {
  if (node.children.size() != 2 && node.children.size() != 3)
    return std::nullopt;
  std::string_view amount = node.children[1].text;
  std::string_view unit;
  if (node.children.size() == 3) {
    unit = node.children[2].text;
  } else {
    size_t offset = amount.find_last_of("0123456789.");
    if (offset == std::string_view::npos)
      return std::nullopt;
    unit = amount.substr(offset + 1);
    amount = amount.substr(0, offset + 1);
  }
  constexpr std::array<std::pair<std::string_view, int>, 6> unitOrders = {{
      {"s", 15},
      {"ms", 12},
      {"us", 9},
      {"ns", 6},
      {"ps", 3},
      {"fs", 0},
  }};
  auto found = std::find_if(unitOrders.begin(), unitOrders.end(),
                            [&](auto entry) { return entry.first == unit; });
  auto parsed = parseDecimal(amount);
  if (found == unitOrders.end() || !parsed || parsed->negative)
    return std::nullopt;
  return scaleDecimalExactlyToLimit(
      *parsed, addDecimalOrder(parsed->exponent10, found->second), UINT64_MAX);
}

using InputDelay = std::optional<ExactDecimal>;

bool readDelay(const SDFNode &delay, unsigned corner, InputDelay &selected) {
  // As at startup, a value may stand without its parentheses.
  const SDFNode *value = &delay;
  if (delay.kind == SDFNode::Kind::List) {
    if (delay.children.empty())
      return true;
    if (delay.children.size() > 1)
      return false;
    value = &delay.children.front();
  }
  if (value->kind != SDFNode::Kind::Atom)
    return false;
  std::string_view spelling = value->text;
  std::array<std::string_view, 3> members{spelling, spelling, spelling};
  auto first = spelling.find(':');
  if (first != std::string_view::npos) {
    auto second = spelling.find(':', first + 1);
    if (second == std::string_view::npos ||
        spelling.find(':', second + 1) != std::string_view::npos)
      return false;
    members = {spelling.substr(0, first),
               spelling.substr(first + 1, second - first - 1),
               spelling.substr(second + 1)};
  }
  for (size_t index = 0; index < members.size(); ++index) {
    if (members[index].empty())
      continue;
    auto parsed = parseDecimal(members[index]);
    if (!parsed)
      return false;
    if (index == corner)
      selected = std::move(*parsed);
  }
  return true;
}

std::string unescapeTerminal(std::string_view spelling) {
  std::string name;
  bool escape = false;
  for (char value : spelling) {
    if (value != '\\' || escape)
      name.push_back(value);
    escape = value == '\\' && !escape;
  }
  return escape ? std::string{} : name;
}

std::optional<std::string> normalizeInstance(std::string_view spelling,
                                             char divider) {
  std::string result;
  while (!spelling.empty()) {
    std::string name;
    size_t end = 0;
    size_t indices = std::string_view::npos;
    for (; end < spelling.size() && spelling[end] != divider &&
           spelling[end] != '.';
         ++end) {
      char value = spelling[end];
      if (value == '\\') {
        if (++end == spelling.size())
          return std::nullopt;
        value = spelling[end];
      } else if (value == '[' && indices == std::string_view::npos) {
        indices = end;
      }
      if (indices == std::string_view::npos)
        name.push_back(value);
    }
    if (name.empty() || end + 1 == spelling.size())
      return std::nullopt;
    auto simple = [](unsigned char value) {
      return std::isalnum(value) || value == '_';
    };
    bool escaped = std::isdigit(static_cast<unsigned char>(name.front())) ||
                   !simple(name.front()) ||
                   std::any_of(name.begin() + 1, name.end(), [&](char value) {
                     return !simple(value) && value != '$';
                   });
    if (!result.empty())
      result.push_back('.');
    if (escaped)
      result.push_back('\\');
    result += name;
    if (escaped)
      result.push_back(' ');
    if (indices != std::string_view::npos)
      result.append(spelling.substr(indices, end - indices));
    spelling.remove_prefix(std::min(end + 1, spelling.size()));
  }
  return result;
}
} // namespace

namespace {

using Path = RuntimeAnnotationTable::Path;
using Specparam = RuntimeAnnotationTable::Specparam;
using DelayBank = std::array<uint64_t, Path::transitionCount>;
using Fields = std::array<std::optional<int64_t>, Path::transitionCount>;

struct Timing {
  DelayBank delays{}, reject{}, error{};
  uint32_t annotatedLimits = 0;
  ProceduralSpecifyPathRule *rule = nullptr;
};

static Fields expand(const Fields &values, size_t count) {
  using Delay = std::optional<int64_t>;
  return talos::timing::expandPathDelays(
      values.data(), count,
      [](Delay a, Delay b) { return a && b ? std::min(a, b) : Delay{}; },
      [](Delay a, Delay b) { return a && b ? std::max(a, b) : Delay{}; });
}

class Annotation {
public:
  Annotation(talos_rt_context *context, std::string_view filename,
             std::string_view table)
      : context(context), filename(filename), table(table) {}

  talos_rt_status run(talos_rt_gc_lane_v1 *lane, talos_rt_string_v1 logPath) {
    if (!readTable())
      return error(TALOS_RT_INVALID_ARGUMENT, "invalid runtime SDF path table");
    if (!readFile())
      return TALOS_RT_OK;
    syntax::SDFParser parser(
        text, RuntimeAnnotationTable::maxInputBytes,
        [&](unsigned line, unsigned column, std::string_view message) {
          warn(line, column, message);
        });
    auto root = parser.parse();
    if (!root)
      return TALOS_RT_OK;
    if (!readHeader(*root))
      return TALOS_RT_OK;
    const bool log = logPath != 0;
    if (log) {
      size_t name = filename.find_last_of("/\\");
      if (name == std::string_view::npos)
        basename = filename;
      else
        basename = filename.substr(name + 1);
    }
    ContextTransaction transaction(context);
    staged.resize(paths.size());
    // The root registers the rules before the first process runs.
    // Read a single snapshot per annotation. No delayed event refers
    // back to a bank once its date is chosen (32.5, 32.7).
    auto *registered = context->proceduralSpecifyPaths.get();
    rules.reserve(paths.size());
    for (const Path &path : paths) {
      if (!registered || path.registration >= registered->registrations.size())
        return TALOS_RT_INVALID_DESIGN;
      auto [dest, index] = registered->registrations[path.registration];
      rules.push_back(&registered->dests[dest].rules[index]);
    }
    // Warn and skip unsupported records (32.3). An invalid value leaves
    // every bank at the value it had before this file.
    for (const SDFNode &child : root->children)
      if (form(child, "CELL") && !applyCell(child, log)) {
        if (failure.empty())
          return TALOS_RT_OK;
        setLastError(context, failure);
        return TALOS_RT_INVALID_DESIGN;
      }
    if (hasNestedLoads())
      return error(TALOS_RT_INVALID_DESIGN, "SDF delays to two ports along one "
                                         "connection are not supported");
    talos_rt_status status;
    if (log) {
      talos_rt_string_v1 entries = 0;
      status = talos_rt_v1_string_create(lane, logEntries.data(),
                                         logEntries.size(), &entries);
      if (status != TALOS_RT_OK)
        return status;
      status = talos_rt_v1_sdf_annotation_log(context, logPath, entries);
      if (status != TALOS_RT_OK)
        return status;
    }
    // Live deliveries keep their dates. Only subsequent selections see
    // the newly annotated transition and pulse limits (32.5, 32.7).
    ContextMutexLock lock(context);
    for (const auto &bank : staged)
      if (bank && bank->rule) {
        bank->rule->delays = bank->delays;
        bank->rule->pulseReject = bank->reject;
        bank->rule->pulseError = bank->error;
        bank->rule->annotatedLimits = bank->annotatedLimits;
      }
    if (labels)
      registered->labels = std::move(*labels);
    return TALOS_RT_OK;
  }

private:
  std::string diagnostic(unsigned line, unsigned column,
                         std::string_view message) const {
    return std::string(filename) + ':' + std::to_string(line) + ':' +
           std::to_string(column) + ": " + std::string(message);
  }

  talos_rt_status error(talos_rt_status status, std::string_view message) {
    setLastError(context, std::string(filename) + ": " + std::string(message));
    return status;
  }

  static void printWarning(const std::string &message) {
    std::fprintf(stderr, "%s\n", message.c_str());
  }

  void warn(unsigned line, unsigned column, std::string_view message) const {
    // IEEE 1800-2023 32.3 (lrm-2023.txt:60954–60965) requires a warning
    // for unannotatable data and preserves previously annotated values.
    printWarning(diagnostic(line, column, "warning: " + std::string(message)));
  }

  bool warn(const SDFNode &node, std::string_view message) const {
    warn(node.line, node.column, message);
    return false;
  }

  bool warnFile(std::string_view message) const {
    printWarning(std::string(filename) + ": warning: " + std::string(message));
    return false;
  }

  bool readHeader(const SDFNode &root) {
    if (!form(root, "DELAYFILE"))
      return warn(root, "expected SDF DELAYFILE");
    for (const SDFNode &child : root.children) {
      if (form(child, "TIMESCALE")) {
        auto scale = readTimescale(child);
        if (scaleFs || !scale || !*scale)
          return warn(child, "invalid SDF TIMESCALE");
        scaleFs = *scale;
      } else if (form(child, "DIVIDER")) {
        if (child.children.size() != 2 ||
            (child.children[1].text != "/" && child.children[1].text != "."))
          return warn(child, "invalid SDF DIVIDER");
        divider = child.children[1].text.front();
      }
    }
    if (!scaleFs)
      return warn(root, "runtime SDF annotation requires TIMESCALE");

    return true;
  }

  bool readTable() {
    RuntimeAnnotationTable::Header header{};
    if (!table.read(header.version) || !table.read(header.targetCount) ||
        !table.read(header.designPrecisionFs) || !table.read(header.corner) ||
        header.version != RuntimeAnnotationTable::version ||
        header.targetCount > RuntimeAnnotationTable::maxTargets ||
        !header.designPrecisionFs || header.designPrecisionFs > INT64_MAX ||
        header.corner > 2 || !context->execution)
      return false;
    designPrecisionFs = header.designPrecisionFs;
    std::string_view factorSpelling;
    if (!table.read(header.sourceCorner) || header.sourceCorner > 2 ||
        !table.read(scope) || !table.read(factorSpelling))
      return false;
    sourceCorner = static_cast<unsigned>(header.sourceCorner);
    if (!factorSpelling.empty()) {
      factor = parseDecimal(factorSpelling);
      if (!factor || factor->negative)
        return false;
    }
    paths.reserve(header.targetCount);
    for (uint64_t target = 0; target < header.targetCount; ++target) {
      Path path{};
      if (!table.read(path.precisionFs) || !path.precisionFs ||
          path.precisionFs % designPrecisionFs)
        return false;
      if (!table.read(path.registration) || !table.read(path.instance) ||
          !table.read(path.cellType) || !table.read(path.input) ||
          !table.read(path.output) || !table.read(path.guard) ||
          !table.read(path.rejectPercent) || !table.read(path.errorPercent) ||
          path.errorPercent > 100 || path.rejectPercent > path.errorPercent ||
          !table.read(path.annotatedLimits) || !table.read(path.unitFs) ||
          !table.read(path.labelDelays) || !table.read(path.labelPulse))
        return false;
      paths.push_back(path);
    }
    uint64_t count = 0;
    if (!table.read(loadsCompiled) || !table.read(unsupportedPorts) ||
        !table.read(count))
      return false;
    for (; count; --count) {
      Specparam specparam;
      if (!table.read(specparam.instance) || !table.read(specparam.cellType) ||
          !table.read(specparam.name) || !table.read(specparam.path) ||
          !table.read(specparam.value) || !table.read(specparam.expression) ||
          !table.read(specparam.unitFs) || !specparam.unitFs ||
          !table.read(specparam.precisionFs) || !specparam.precisionFs ||
          !table.read(specparam.fixed))
        return false;
      specparams.emplace(specparam.path, specparam);
    }
    return table.empty();
  }

  bool readFile() {
    std::unique_ptr<FILE, decltype(&std::fclose)> stream(
        std::fopen(std::string(filename).c_str(), "rb"), &std::fclose);
    if (!stream)
      return warnFile("could not open SDF annotation input");
    talos_rt_close_on_exec(stream.get());
    std::array<char, 8192> chunk;
    while (size_t count =
               std::fread(chunk.data(), 1, chunk.size(), stream.get())) {
      if (count > RuntimeAnnotationTable::maxInputBytes - text.size())
        return warnFile("runtime SDF annotation exceeds its input byte limit");
      text.append(chunk.data(), count);
    }
    if (std::ferror(stream.get()))
      return warnFile("could not read SDF annotation input");
    return true;
  }

  void skipped(const SDFNode &node, std::string_view cellType) const {
    std::string keyword =
        node.children.empty() ? "" : node.children.front().text;
    if (keyword.empty() ||
        keyword.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQR"
                                  "STUVWXYZ0123456789_") != std::string::npos)
      keyword = "record";
    warn(node, "cannot apply SDF " + keyword + " to cell '" +
                   std::string(cellType) + "'");
  }

  bool applyCell(const SDFNode &cell, bool log) {
    std::string_view cellType, instance;
    bool hasInstance = false;
    for (const SDFNode &child : cell.children) {
      if (form(child, "CELLTYPE") && child.children.size() == 2 &&
          child.children[1].kind == SDFNode::Kind::String)
        cellType = child.children[1].text;
      if (form(child, "INSTANCE") && child.children.size() <= 2) {
        hasInstance = true;
        if (child.children.size() == 2)
          instance = child.children[1].text;
      }
    }
    if (cellType.empty() || !hasInstance)
      return warn(cell, "SDF CELL needs CELLTYPE and INSTANCE");
    bool wildcard = instance == "*";
    auto normalized = wildcard ? std::optional<std::string>(std::in_place)
                               : normalizeInstance(instance, divider);
    if (!normalized)
      return warn(cell, "invalid SDF CELL instance path");
    for (const SDFNode &child : cell.children) {
      if (form(child, "CELLTYPE") || form(child, "INSTANCE") ||
          &child == &cell.children.front())
        continue;
      if (form(child, "TIMINGENV"))
        continue;
      if (form(child, "LABEL")) {
        if (!applyLabels(child, cellType, *normalized, wildcard, log))
          return false;
        continue;
      }
      if (!form(child, "DELAY")) {
        skipped(child, cellType);
        continue;
      }
      for (const SDFNode &mode : child.children) {
        if (&mode == &child.children.front())
          continue;
        bool increment = form(mode, "INCREMENT");
        if (!increment && !form(mode, "ABSOLUTE")) {
          skipped(mode, cellType);
          continue;
        }
        for (size_t index = 1; index < mode.children.size(); ++index) {
          if (!applyPath(mode.children[index], cellType, *normalized, wildcard,
                         increment, log))
            return false;
        }
      }
    }
    return true;
  }

  bool applyPath(const SDFNode &record, std::string_view cellType,
                 std::string_view instance, bool wildcard, bool increment,
                 bool log) {
    const SDFNode *item = &record;
    bool fallback = form(record, "CONDELSE");
    bool conditional = form(record, "COND");
    if ((conditional || fallback) && record.children.size() >= 2)
      item = &record.children.back();
    PathCondition::Expression guard;
    if (conditional)
      guard = PathCondition::condition(record);
    bool percent = form(*item, "PATHPULSEPERCENT");
    bool pulse = percent || form(*item, "PATHPULSE");
    auto &args = item->children;
    bool all = pulse && args.size() >= 2 && args[1].kind == SDFNode::Kind::List;
    size_t first = all ? 1 : 3;
    size_t count = args.size() > first ? args.size() - first : 0;
    auto skip = [&] {
      skipped(record, cellType);
      return true;
    };
    const bool interconnect = form(*item, "INTERCONNECT");
    const bool load = item == &record &&
                      (interconnect || form(record, "PORT") ||
                       form(record, "NETDELAY"));
    if (load && !interconnect) {
      first = 2;
      count = args.size() > first ? args.size() - first : 0;
    }
    if (pulse ? (count != 1 && count != 2)
              : ((!load && !form(*item, "IOPATH")) ||
                 !talos::timing::isPathDelayCount(count)))
      return skip();
    uint32_t edge = 0;
    std::string input, output;
    PortName from, to;
    if (load) {
      if (!readPort(args[first - 1], to) ||
          (interconnect && !readPort(args[1], from)))
        return skip();
      input = from.port;
      output = to.port;
    } else if (!all) {
      auto *source = &args[1];
      if (source->kind == SDFNode::Kind::List && source->children.size() == 2) {
        edge = form(*source, "posedge") ? 1 : form(*source, "negedge") ? 2 : 0;
        if (!edge)
          return skip();
        source = &source->children[1];
      }
      if (source->kind != SDFNode::Kind::Atom ||
          args[2].kind != SDFNode::Kind::Atom)
        return skip();
      input = unescapeTerminal(source->text);
      output = unescapeTerminal(args[2].text);
    }
    struct Field {
      InputDelay delay, reject, error;
      bool limits = false;
    };
    std::array<Field, 12> fields;
    auto read = [&](const SDFNode &node, InputDelay &value) {
      if (!readDelay(node, sourceCorner, value) ||
          (value && value->negative && (!increment || percent)))
        return false;
      if (value && factor && !percent) {
        uint64_t cost = decimalLimbCount(value->significand) *
                        decimalLimbCount(factor->significand);
        if (cost > RuntimeAnnotationTable::maxApplicationWork - work)
          return false;
        work += cost;
        value = multiplyDecimal(*value, *factor);
      }
      return true;
    };
    for (size_t i = 0; i < count; ++i) {
      auto &field = fields[i];
      auto &value = args[first + i];
      auto &parts = value.children;
      field.limits =
          !pulse && !parts.empty() && parts.front().kind == SDFNode::Kind::List;
      if (field.limits) {
        if (parts.size() < 2 || parts.size() > 3 ||
            !read(parts[0], field.delay) || !read(parts[1], field.reject) ||
            !read(parts.back(), field.error))
          return warn(record, "invalid SDF path delay or pulse limit");
      } else if (!read(value, field.delay))
        return warn(record, "invalid SDF delay value");
    }
    bool matched = false;
    auto kind = args.front().text;
    for (size_t target = 0; target < paths.size(); ++target) {
      if (++work > RuntimeAnnotationTable::maxApplicationWork)
        return warn(record, "runtime SDF application-work limit exceeded");
      const Path &path = paths[target];
      auto *rule = rules[target];
      if (rule->inputs.empty() != load)
        continue;
      if (load) {
        std::string source;
        if (path.output != output ||
            !loadMatches(path, cellType, instance, wildcard, from, to, source))
          continue;
        if (interconnect)
          switch (sourceKind(path, source, from.port)) {
          case SourceKind::Missing:
            warn(record, "the source of this INTERCONNECT is not on the net of "
                         "its load");
            break;
          case SourceKind::OneOfSeveral:
            return stop(record, "an SDF INTERCONNECT delay from one of several "
                                "sources of a net is not supported");
          case SourceKind::Sole:
            break;
          }
      } else if (path.cellType != cellType ||
                 (!wildcard && path.instance != instance) ||
                 (!all && (path.input != input || path.output != output))) {
        continue;
      }
      if ((edge && rule->edge() != edge) ||
          (fallback && rule->condition() != 2) ||
          (conditional && (rule->condition() != 1 ||
                           !PathCondition::matches(path.guard, guard))))
        continue;
      matched = true;
      auto &next = staged[target];
      if (!next)
        next = snapshot(target);
      std::vector<AnnotationLogField> logFields;
      // Round percentages to the module precision (30.7.2, 32.7).
      auto ratio = [&](uint64_t ticks,
                       ExactDecimal factor) -> std::optional<int64_t> {
        auto amount = parseDecimal(std::to_string(ticks));
        auto product = multiplyDecimal(*amount, factor);
        product.exponent10 = addDecimalOrder(product.exponent10, -2);
        return roundDelay(product, designPrecisionFs, path.precisionFs);
      };
      Fields changes{}, reject{}, error{};
      auto convert = [&](const InputDelay &value, auto &out) {
        if (!value)
          return true;
        out = roundDelay(*value, scaleFs, path.precisionFs);
        return bool(out);
      };
      if (pulse) {
        for (size_t j : {0u, 1u}) {
          auto &limit = fields[j ? count - 1 : 0].delay;
          if (!limit)
            continue;
          auto &bank = j ? error : reject;
          for (unsigned i = 0; i < 12; ++i) {
            if (percent)
              bank[i] = ratio(next->delays[i], *limit);
            else
              convert(limit, bank[i]);
            if (!bank[i])
              return warn(record, "invalid SDF pulse limit");
          }
        }
      } else {
        for (size_t i = 0; i < count; ++i) {
          auto &f = fields[i];
          if (!convert(f.delay, changes[i]) || !convert(f.reject, reject[i]) ||
              !convert(f.error, error[i]))
            return warn(record, "invalid SDF delay value");
          if (!f.limits && changes[i]) {
            auto scaled = [&](uint64_t percent) {
              __int128 steps = *changes[i] / int64_t(path.precisionFs);
              return int64_t((steps * percent + (steps < 0 ? -50 : 50)) / 100 *
                             path.precisionFs);
            };
            reject[i] = scaled(path.rejectPercent);
            error[i] = scaled(path.errorPercent);
          }
        }
        // Table 32-4 expands increments before addition, including the X/Z
        // entries. A missing field retains its own previous value (32.3).
        changes = expand(changes, count);
        reject = expand(reject, count);
        error = expand(error, count);
      }
      for (size_t i = 0; i < Path::transitionCount; ++i) {
        auto update = [&](uint64_t &ticks, std::optional<int64_t> change,
                          const char *label) {
          if (!change)
            return true;
          __int128 value = *change / int64_t(designPrecisionFs);
          if (increment)
            value += ticks;
          if (value > INT64_MAX)
            return false;
          ticks = value < 0 ? 0 : uint64_t(value);
          if (pulse)
            ticks = std::min(ticks, next->delays[i]);
          if (log && (label == std::string_view("value") || pulse))
            logFields.push_back({label, i, std::to_string(*change) + "fs"});
          return true;
        };
        if (reject[i])
          next->annotatedLimits |= 1u << i;
        if (error[i])
          next->annotatedLimits |= 1u << (12 + i);
        if (!update(next->delays[i], changes[i], "value") ||
            !update(next->reject[i], reject[i], "reject") ||
            !update(next->error[i], error[i], "error") ||
            next->reject[i] > next->error[i])
          return warn(record, "invalid SDF path delay or pulse limits");
      }
      if (log) {
        std::string name(scope);
        if (!path.instance.empty()) {
          if (!name.empty())
            name.push_back('.');
          name.append(path.instance);
        }
        appendAnnotationLogEntry(logEntries, basename, record.line,
                                 record.column, kind, name, logFields);
      }
    }
    if (load && !matched && !loadsCompiled)
      return stop(record, "compile again: the SDF file had no interconnect "
                          "delays at compile time");
    if (load && !matched && !wildcard) {
      const std::string loadInstance = join(instance, to.instance);
      if (anyLine(unsupportedPorts, [&](auto scope, auto name) {
            return scope == loadInstance && name == to.port;
          }))
        return stop(record, "an SDF interconnect delay needs an input port of "
                            "an integral type");
    }
    if (!matched) {
      if (load)
        warn(record, std::string(kind) + " has no input port '" +
                         (to.instance.empty() ? "" : to.instance + ".") +
                         to.port + "' with an adjustable delay");
      else if (conditional)
        warn(record, "SDF condition does not match a specify path from '" +
                         input + "' to '" + output + "'");
      else
        warn(record,
             std::string(kind) + " has no writable specify path in this scope");
      if (log)
        appendAnnotationLogEntry(logEntries, basename, record.line,
                                 record.column, kind, instance, {},
                                 /*skipped=*/true);
    }
    return true;
  }

  Timing snapshot(size_t target) const {
    ProceduralSpecifyPathRule *rule = rules[target];
    return {rule->delays, rule->pulseReject, rule->pulseError,
            rule->annotatedLimits | uint32_t(paths[target].annotatedLimits),
            rule};
  }

  // The value of a specparam after the LABELs so far.
  std::optional<LabelValue> specparamValue(std::string_view name) {
    if (auto found = labels->values.find(name); found != labels->values.end())
      return found->second;
    auto specparam = specparams.find(name);
    if (specparam == specparams.end())
      return std::nullopt;
    auto parameter = [&](std::string_view name) { return specparamValue(name); };
    if (!labels->dependent.count(name))
      return LabelExpression::evaluate(specparam->second.value, parameter);
    auto value =
        LabelExpression::evaluate(specparam->second.expression, parameter);
    if (value)
      labels->values.emplace(name, *value);
    return value;
  }

  static bool dependsOn(std::string_view expression,
                        const std::set<std::string_view> &names) {
    bool found = false;
    LabelExpression::forEachToken(expression, [&](std::string_view token) {
      found |= !token.empty() && token.front() == 'p' &&
               names.count(token.substr(1)) != 0;
    });
    return found;
  }

  /// The femtoseconds of a path delay, or -1 (30.5.1).
  static int64_t delayFemtoseconds(const LabelValue &value, uint64_t unitFs,
                                   uint64_t precisionFs) {
    if (value.isNegative())
      return 0;
    if (!value.isReal())
      return value.bits > uint64_t(INT64_MAX) / unitFs
                 ? -1
                 : int64_t(value.bits * unitFs);
    double result = std::round(value.real * double(unitFs / precisionFs)) *
                    double(precisionFs);
    return result < 0x1p63 ? int64_t(result) : -1;
  }

  bool applyLabels(const SDFNode &section, std::string_view cellType,
                   std::string_view instance, bool wildcard, bool log) {
    for (const SDFNode &mode : section.children) {
      if (&mode == &section.children.front())
        continue;
      bool increment = form(mode, "INCREMENT");
      if (!increment && !form(mode, "ABSOLUTE")) {
        skipped(mode, cellType);
        continue;
      }
      for (size_t index = 1; index < mode.children.size(); ++index)
        if (!applyLabel(mode.children[index], cellType, instance, wildcard,
                        increment, log))
          return false;
    }
    return true;
  }

  bool applyLabel(const SDFNode &record, std::string_view cellType,
                  std::string_view instance, bool wildcard, bool increment,
                  bool log) {
    InputDelay delay;
    if (record.kind != SDFNode::Kind::List || record.children.size() != 2 ||
        record.children[0].kind != SDFNode::Kind::Atom ||
        !readDelay(record.children[1], sourceCorner, delay))
      return warn(record, "invalid SDF LABEL");
    const std::string name = unescapeTerminal(record.children[0].text);
    if (delay && factor)
      delay = multiplyDecimal(*delay, *factor);
    bool matched = false;
    for (const auto &[path, specparam] : specparams) {
      if (++work > RuntimeAnnotationTable::maxApplicationWork)
        return warn(record, "runtime SDF application-work limit exceeded");
      if (specparam.name != name || specparam.cellType != cellType ||
          (!wildcard && specparam.instance != instance))
        continue;
      matched = true;
      if (!delay)
        continue;
      auto femtoseconds = roundDelay(*delay, scaleFs, specparam.precisionFs);
      if (!femtoseconds)
        return warn(record, "invalid SDF delay value");
      if (!setSpecparam(record, specparam, *femtoseconds, increment))
        return false;
      if (log)
        appendAnnotationLogEntry(
            logEntries, basename, record.line, record.column, "LABEL",
            join(join(scope, specparam.instance), name),
            {{"value", 0, std::to_string(*femtoseconds) + "fs"}});
    }
    if (!matched) {
      warn(record, "SDF LABEL '" + name + "' does not match a specparam");
      if (log)
        appendAnnotationLogEntry(logEntries, basename, record.line,
                                 record.column, "LABEL", instance, {},
                                 /*skipped=*/true);
    }
    return true;
  }

  bool setSpecparam(const SDFNode &record, const Specparam &specparam,
                    int64_t femtoseconds, bool increment) {
    if (!labels)
      labels = context->proceduralSpecifyPaths
                   ? context->proceduralSpecifyPaths->labels
                   : SDFLabelState{};
    auto unknown = [&] {
      return stop(record, "a delay has no known value after this SDF LABEL");
    };
    auto old = specparamValue(specparam.path);
    if (!old)
      return unknown();
    double value = double(femtoseconds) / double(specparam.unitFs) +
                   (increment ? old->asReal() : 0);
    std::optional<LabelValue> next = LabelValue::makeReal(value);
    if (!old->isReal())
      next = next->castTo(old->width, old->isSigned);
    if (!next)
      return unknown();
    // An initializer that names a changed specparam has a new value, also after
    // its own earlier LABEL.
    std::set<std::string_view> changed{specparam.path};
    for (bool more = true; more;) {
      more = false;
      for (const auto &[path, other] : specparams)
        if (!changed.count(path) && dependsOn(other.expression, changed)) {
          changed.insert(path);
          more = true;
        }
    }
    for (std::string_view path : changed) {
      if (const Specparam &user = specparams.find(path)->second; user.fixed)
        return stop(record, "SDF LABEL can't change specparam '" +
                                std::string(user.name) +
                                "' during simulation: it is used outside of "
                                "module path delays");
      if (auto value = labels->values.find(path); value != labels->values.end())
        labels->values.erase(value);
      if (path != specparam.path)
        labels->dependent.emplace(path);
    }
    labels->values.insert_or_assign(std::string(specparam.path), *next);
    for (size_t target = 0; target != paths.size(); ++target)
      if (!updatePath(target, changed))
        return unknown();
    return true;
  }

  // Compute the delays and limits of a path that depend on `changed` again.
  bool updatePath(size_t target, const std::set<std::string_view> &changed) {
    const Path &path = paths[target];
    auto &next = staged[target];
    // Reads the expressions in `text`, and a bit for each that has changed.
    auto read = [&](std::string_view text, Fields &values, size_t &count,
                    unsigned &mask) {
      for (count = 0; !text.empty(); ++count) {
        size_t end = text.find("\n\n");
        if (end == std::string_view::npos || count == values.size())
          return false;
        auto expression = text.substr(0, end);
        text.remove_prefix(end + 2);
        auto value = LabelExpression::evaluate(
            expression,
            [&](std::string_view name) { return specparamValue(name); });
        int64_t femtoseconds =
            value ? delayFemtoseconds(*value, path.unitFs, path.precisionFs)
                  : -1;
        if (femtoseconds < 0)
          return false;
        values[count] = femtoseconds;
        if (dependsOn(expression, changed))
          mask |= 1u << count;
      }
      return true;
    };
    if (path.labelDelays.empty() || (!dependsOn(path.labelDelays, changed) &&
                                     !dependsOn(path.labelPulse, changed)))
      return true;
    Fields delays{}, pulse{};
    size_t count = 0, limits = 0;
    unsigned delayMask = 0, pulseMask = 0;
    if (!read(path.labelDelays, delays, count, delayMask) ||
        !read(path.labelPulse, pulse, limits, pulseMask) ||
        !talos::timing::isPathDelayCount(count))
      return false;
    if (!next)
      next = snapshot(target);
    delays = expand(delays, count);
    std::array<bool, 12> mask{};
    for (size_t i = 0; i != count; ++i)
      mask[i] = delayMask & (1u << i);
    auto either = [](bool a, bool b) { return a || b; };
    mask = talos::timing::expandPathDelays(mask.data(), count, either, either);
    auto limit = [&](uint64_t &ticks, unsigned bit, uint64_t percent,
                     unsigned which, size_t i) {
      if (next->annotatedLimits & (1u << bit))
        return;
      if (limits == 2) {
        if (pulseMask & (1u << which))
          ticks = uint64_t(*pulse[which]) / designPrecisionFs;
      } else if (mask[i]) {
        // The default limits follow the delay (30.7.2).
        uint64_t steps = uint64_t(*delays[i]) / path.precisionFs;
        ticks = uint64_t((__int128(steps) * percent + 50) / 100) *
                (path.precisionFs / designPrecisionFs);
      }
    };
    for (size_t i = 0; i != Path::transitionCount; ++i) {
      if (mask[i])
        next->delays[i] = uint64_t(*delays[i]) / designPrecisionFs;
      limit(next->reject[i], i, path.rejectPercent, 0, i);
      limit(next->error[i], 12 + i, path.errorPercent, 1, i);
      next->error[i] = std::max(next->error[i], next->reject[i]);
    }
    return true;
  }

  /// A port as an INTERCONNECT, PORT or NETDELAY names it, from the scope of the
  /// CELL (32.4.4).
  struct PortName {
    std::string instance, port;
  };

  bool readPort(const SDFNode &node, PortName &name) const {
    if (node.kind != SDFNode::Kind::Atom)
      return false;
    std::string_view text = node.text;
    size_t split = std::string_view::npos;
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\\')
        ++i;
      else if (text[i] == divider || text[i] == '.')
        split = i;
    }
    if (split != std::string_view::npos) {
      auto instance = normalizeInstance(text.substr(0, split), divider);
      if (!instance || instance->empty())
        return false;
      name.instance = std::move(*instance);
      text.remove_prefix(split + 1);
    }
    name.port = unescapeTerminal(text);
    return !name.port.empty();
  }

  static std::string join(std::string_view scope, std::string_view name) {
    std::string result(scope);
    if (!scope.empty() && !name.empty())
      result.push_back('.');
    return result.append(name);
  }

  /// Calls `visit` with both parts of each line of `text` until one is true.
  template <typename Visit>
  static bool anyLine(std::string_view text, Visit visit) {
    while (!text.empty()) {
      auto line = text.substr(0, text.find('\n'));
      text.remove_prefix(std::min(line.size() + 1, text.size()));
      size_t tab = std::min(line.find('\t'), line.size());
      if (visit(line.substr(0, tab),
                line.substr(std::min(tab + 1, line.size()))))
        return true;
    }
    return false;
  }

  /// Whether `path` is the load `to` of a CELL. Then `source` is the instance
  /// of `from`.
  static bool loadMatches(const Path &path, std::string_view cellType,
                          std::string_view instance, bool wildcard,
                          const PortName &from, const PortName &to,
                          std::string &source) {
    return anyLine(path.cellType, [&](auto scope, auto type) {
      if (type != cellType || (!wildcard && scope != instance) ||
          path.instance != join(scope, to.instance))
        return false;
      source = join(scope, from.instance);
      return true;
    });
  }

  enum class SourceKind { Missing, OneOfSeveral, Sole };
  static SourceKind sourceKind(const Path &path, std::string_view instance,
                               std::string_view port) {
    SourceKind kind = SourceKind::Missing;
    anyLine(path.guard, [&](std::string_view line, std::string_view name) {
      if (line == "*")
        kind = SourceKind::Sole;
      else if (line.front() != '^' && line.substr(1) == instance &&
               name == port)
        kind = line.front() == '1' ? SourceKind::Sole
                                   : SourceKind::OneOfSeveral;
      return kind != SourceKind::Missing;
    });
    return kind;
  }

  /// The port of an outer instance through which a load gets its signal can
  /// have a delay too. Each delay counts from the source (32.4.4), which a
  /// chain of two ports can't do.
  bool hasNestedLoads() const {
    std::map<std::pair<std::string_view, std::string_view>, size_t> loads;
    for (size_t i = 0; i != paths.size(); ++i)
      if (rules[i]->inputs.empty())
        loads.emplace(std::pair(paths[i].instance, paths[i].output), i);
    auto delayed = [&](size_t index) {
      const auto &delays =
          staged[index] ? staged[index]->delays : rules[index]->delays;
      return std::any_of(delays.begin(), delays.end(),
                         [](uint64_t delay) { return delay != 0; });
    };
    for (const auto &entry : loads) {
      if (!staged[entry.second] || !delayed(entry.second))
        continue;
      std::vector<size_t> pending{entry.second};
      std::unordered_set<size_t> seen;
      while (!pending.empty()) {
        size_t inner = pending.back();
        pending.pop_back();
        if (anyLine(paths[inner].guard, [&](std::string_view line,
                                            std::string_view name) {
              auto outer = line.front() == '^'
                               ? loads.find({line.substr(1), name})
                               : loads.end();
              if (outer == loads.end() || !seen.insert(outer->second).second)
                return false;
              pending.push_back(outer->second);
              return delayed(outer->second);
            }))
          return true;
      }
    }
    return false;
  }

  /// Stops the simulation: the design would run with a wrong delay.
  bool stop(const SDFNode &node, std::string_view message) {
    failure = diagnostic(node.line, node.column, message);
    return false;
  }

  std::string failure;
  uint64_t loadsCompiled = 1;
  std::string_view unsupportedPorts;
  std::map<std::string_view, Specparam> specparams;
  /// The state of the context with the changes of this file.
  std::optional<SDFLabelState> labels;
  talos_rt_context *context;
  std::string_view filename;
  std::string_view basename;
  TableReader table;
  std::vector<Path> paths;
  std::vector<ProceduralSpecifyPathRule *> rules;
  std::vector<std::optional<Timing>> staged;
  std::string text;
  std::string logEntries;
  uint64_t work = 0;
  uint64_t scaleFs = 0;
  uint64_t designPrecisionFs = 0;
  unsigned sourceCorner = 0;
  std::string_view scope;
  std::optional<ExactDecimal> factor;
  char divider = '/';
};
} // namespace

extern "C" TALOS_RT_FEATURE_TEXT talos_rt_status
talos_rt_v1_sdf_annotate(talos_rt_context *context, talos_rt_gc_lane_v1 *lane,
                         talos_rt_string_v1 path, talos_rt_string_v1 logPath,
                         const char *table, uint64_t tableBytes) {
  if (!context || !lane || !table || tableBytes > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    char scratch[8]{};
    const char *bytes = nullptr;
    uint64_t size = 0;
    talos_rt_status status =
        talos_rt_v1_string_view(path, scratch, &bytes, &size);
    if (status != TALOS_RT_OK)
      return status;
    std::string_view filename(bytes, size);
    if (filename.empty() || filename.find('\0') != std::string_view::npos) {
      std::fprintf(stderr, "warning: invalid SDF annotation input path\n");
      return TALOS_RT_OK;
    }
    return Annotation(context, filename, {table, size_t(tableBytes)})
        .run(lane, logPath);
  });
}
