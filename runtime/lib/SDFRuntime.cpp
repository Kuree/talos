//===- SDFRuntime.cpp - SDF annotation during simulation -----------------===//

#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/SDFAnnotationLog.h"
#include "talos/Runtime/SDFDecimal.h"
#include "talos/Runtime/SDFRuntimeLayout.h"
#include "talos/Runtime/SDFSyntax.h"
#include "talos/Runtime/TimingPathDelays.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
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
  if (delay.kind != SDFNode::Kind::List || delay.children.size() > 1)
    return {};
  if (delay.children.empty())
    return true;
  if (delay.children.front().kind != SDFNode::Kind::Atom)
    return {};
  std::string_view spelling = delay.children.front().text;
  std::array<std::string_view, 3> members{spelling, spelling, spelling};
  auto first = spelling.find(':');
  if (first != std::string_view::npos) {
    auto second = spelling.find(':', first + 1);
    if (second == std::string_view::npos ||
        spelling.find(':', second + 1) != std::string_view::npos)
      return {};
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
using DelayBank = std::array<uint64_t, Path::transitionCount>;
using Fields = std::array<std::optional<int64_t>, Path::transitionCount>;

struct Timing {
  DelayBank delays{}, reject{}, error{};
  ProceduralSpecifyPathRule *rule = nullptr;
};

static Fields expand(const Fields &values, size_t count) {
  using Delay = std::optional<int64_t>;
  return talos::timing::expandPathDelays(
      values.data(), count,
      [](Delay a, Delay b) { return a && b ? std::min(a, b) : Delay{}; },
      [](Delay a, Delay b) { return a && b ? std::max(a, b) : Delay{}; });
}

static std::string conditionText(std::string_view text) {
  std::string result;
  for (unsigned char c : text)
    if (!std::isspace(c))
      result += c;
  // Ignore parentheses enclosing the entire expression, preserving
  // parentheses that group individual operands.
  while (result.size() >= 2 && result.front() == '(' && result.back() == ')') {
    size_t depth = 0, i = 0;
    for (; i < result.size(); ++i) {
      if (result[i] == '(')
        ++depth;
      else if (result[i] == ')' && --depth == 0)
        break;
    }
    if (i != result.size() - 1)
      break;
    result = result.substr(1, result.size() - 2);
  }
  return result;
}

static void appendCondition(const SDFNode &node, std::string &text) {
  if (node.kind == SDFNode::Kind::List) {
    text += '(';
    for (const auto &child : node.children)
      appendCondition(child, text);
    text += ')';
  } else if (node.kind == SDFNode::Kind::Atom)
    text += node.text;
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
    // Each variable path owns a distinct set of delay cells. Resolve the
    // first cell to its registered bank once per annotation, including when
    // several declarations share the same terminals (32.4.1).
    if (context->proceduralSpecifyPaths) {
      ContextMutexLock lock(context);
      for (auto &dest : context->proceduralSpecifyPaths->dests)
        for (auto &rule : dest.rules) {
          if (rule.sdfDelayCellHandles.size() != Path::transitionCount)
            continue;
          uint32_t id;
          int64_t offset;
          if (decodeNativeStatic(rule.sdfDelayCellHandles.front(), id, offset))
            if (auto *cell = findNativeStaticState(context, id))
              rules[cell->bitOffset + offset] = &rule;
        }
    }
    // IEEE 1800-2023 32.3 (lrm-2023.txt:60954–60965): warn and skip
    // unsupported records. An invalid value rejects this file's staged
    // update before publishing any cell, and the simulation continues.
    for (const SDFNode &child : root->children)
      if (form(child, "CELL") && !applyCell(child, log))
        return TALOS_RT_OK;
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
    for (size_t target = 0; target < staged.size(); ++target) {
      if (!staged[target])
        continue;
      for (size_t slot = 0; slot < paths[target].cellCount; ++slot) {
        status = talos_rt_write_delay_cell(context, paths[target].cells[slot],
                                           staged[target]->delays[slot]);
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    if (std::any_of(paths.begin(), paths.end(),
                    [](const Path &p) { return p.cellCount == 3; }))
      talos_rt_refresh_procedural_path_sdf_delays(context);
    // Live deliveries keep their dates. Only subsequent selections see
    // the newly annotated transition and pulse limits (32.5, 32.7).
    ContextMutexLock lock(context);
    for (const auto &bank : staged)
      if (bank && bank->rule) {
        bank->rule->delays = bank->delays;
        bank->rule->pulseReject = bank->reject;
        bank->rule->pulseError = bank->error;
      }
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
    uint64_t stateBits = context->execution->state_bit_count;
    paths.reserve(header.targetCount);
    for (uint64_t target = 0; target < header.targetCount; ++target) {
      Path path{};
      if (!table.read(path.precisionFs) || !path.precisionFs ||
          path.precisionFs % designPrecisionFs)
        return false;
      if (!table.read(path.cellCount) ||
          (path.cellCount != 3 && path.cellCount != Path::transitionCount))
        return false;
      for (size_t slot = 0; slot < path.cellCount; ++slot) {
        uint64_t &cell = path.cells[slot];
        if (!table.read(cell) || cell > stateBits || stateBits - cell < 64)
          return false;
      }
      if (!table.read(path.instance) || !table.read(path.cellType) ||
          !table.read(path.input) || !table.read(path.output))
        return false;
      if (path.cellCount == Path::transitionCount &&
          (!table.read(path.guard) || !table.read(path.rejectPercent) ||
           !table.read(path.errorPercent) || path.errorPercent > 100 ||
           path.rejectPercent > path.errorPercent))
        return false;
      paths.push_back(path);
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
      if (!form(child, "DELAY")) {
        warn(child, "unsupported runtime SDF CELL construct");
        continue;
      }
      for (const SDFNode &mode : child.children) {
        if (&mode == &child.children.front())
          continue;
        bool increment = form(mode, "INCREMENT");
        if (!increment && !form(mode, "ABSOLUTE")) {
          warn(mode, "unsupported runtime SDF DELAY construct");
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
    std::string guard;
    if ((conditional || fallback) && record.children.size() >= 2) {
      item = &record.children.back();
      for (size_t i = 1; i + 1 < record.children.size(); ++i)
        appendCondition(record.children[i], guard);
    }
    bool percent = form(*item, "PATHPULSEPERCENT");
    bool pulse = percent || form(*item, "PATHPULSE");
    auto &args = item->children;
    bool all = pulse && args.size() >= 2 && args[1].kind == SDFNode::Kind::List;
    size_t first = all ? 1 : 3;
    size_t count = args.size() > first ? args.size() - first : 0;
    auto skip = [&] {
      warn(record, "unsupported runtime SDF delay construct");
      return true;
    };
    if (pulse ? (count != 1 && count != 2)
              : (!form(*item, "IOPATH") ||
                 !talos::timing::isPathDelayCount(count)))
      return skip();
    uint32_t edge = 0;
    std::string input, output;
    if (!all) {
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
        return warn(record, "invalid runtime SDF delay value");
    }
    bool matched = false;
    auto kind = args.front().text;
    for (size_t target = 0; target < paths.size(); ++target) {
      if (++work > RuntimeAnnotationTable::maxApplicationWork)
        return warn(record, "runtime SDF application-work limit exceeded");
      const Path &path = paths[target];
      if (path.cellType != cellType ||
          (!wildcard && path.instance != instance) ||
          (!all && (path.input != input || path.output != output)))
        continue;
      auto found = rules.find(path.cells[0]);
      auto *rule = found == rules.end() ? nullptr : found->second;
      if ((edge && (!rule || rule->edge() != edge)) ||
          (fallback && (!rule || rule->condition() != 2)) ||
          (conditional &&
           (!rule || rule->condition() != 1 || guard.empty() ||
            conditionText(path.guard) != conditionText(guard))) ||
          (pulse && !rule))
        continue;
      matched = true;
      auto &next = staged[target];
      if (!next) {
        next.emplace();
        next->rule = rule;
        if (rule) {
          next->reject = rule->pulseReject;
          next->error = rule->pulseError;
        }
        for (size_t i = 0; i < path.cellCount; ++i)
          if (talos_rt_read_delay_cell(context, path.cells[i],
                                       next->delays[i]) != TALOS_RT_OK)
            return warn(record, "cannot read the specify path delay");
      }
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
            return warn(record, "invalid runtime SDF delay value");
          if (rule && !f.limits && changes[i]) {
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
        if (path.cellCount == Path::transitionCount) {
          changes = expand(changes, count);
          reject = expand(reject, count);
          error = expand(error, count);
        } else if (count == 1)
          changes.fill(changes.front());
        else if (count == 2 && changes[0] && changes[1])
          changes[2] = std::min(*changes[0], *changes[1]);
      }
      for (size_t i = 0; i < path.cellCount; ++i) {
        auto update = [&](uint64_t &ticks, std::optional<int64_t> change,
                          const char *label) {
          if (!change)
            return true;
          __int128 value = *change / int64_t(designPrecisionFs);
          if (increment)
            value += ticks;
          if (value > INT64_MAX || (!rule && value < 0))
            return false;
          ticks = value < 0 ? 0 : uint64_t(value);
          if (pulse)
            ticks = std::min(ticks, next->delays[i]);
          if (log && (label == std::string_view("value") || pulse))
            logFields.push_back({label, i, std::to_string(*change) + "fs"});
          return true;
        };
        if (!update(next->delays[i], changes[i], "value") ||
            (rule && (!update(next->reject[i], reject[i], "reject") ||
                      !update(next->error[i], error[i], "error") ||
                      next->reject[i] > next->error[i])))
          return warn(record, rule ? "invalid SDF path delay or pulse limits"
                                   : "SDF INCREMENT produces an invalid delay");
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
    if (!matched) {
      warn(record,
           std::string(kind) + " has no writable specify path in this scope");
      if (log)
        appendAnnotationLogEntry(logEntries, basename, record.line,
                                 record.column, kind, instance, {},
                                 /*skipped=*/true);
    }
    return true;
  }

  talos_rt_context *context;
  std::string_view filename;
  std::string_view basename;
  TableReader table;
  std::vector<Path> paths;
  std::unordered_map<uint64_t, ProceduralSpecifyPathRule *> rules;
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
