//===- SDFAnnotator.h - Annotation of a design with SDF --------*- C++ -*-===//
//
// The one implementation of $sdf_annotate (IEEE 1800-2023 clause 32). It finds
// the objects that the records of a file name, computes their new delays,
// limits and values, and words each message. The compiler runs it for calls at
// the start of the simulation and the runtime for later ones; it needs neither
// LLVM nor the runtime.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_SDFANNOTATOR_H
#define TALOS_RUNTIME_SDFANNOTATOR_H

#include "talos/Runtime/SDFAnnotationLog.h"
#include "talos/Runtime/SDFLabel.h"
#include "talos/Runtime/SDFRecords.h"
#include "talos/Runtime/SDFTable.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace talos::sdf {

/// The delays and pulse limits of a path in femtoseconds, by the transitions of
/// Table 30-3.
struct AnnotatedTiming {
  static constexpr int64_t unknown = -1;
  using Bank = std::array<int64_t, 12>;
  Bank delays{}, reject{}, error{};
  /// The reject limits that SDF has set, a bit for each transition, then the
  /// error limits. A later LABEL does not change them.
  uint32_t limits = 0;

  bool isKnown() const {
    for (const Bank *bank : {&delays, &reject, &error})
      if (std::find(bank->begin(), bank->end(), unknown) != bank->end())
        return false;
    return true;
  }
};

/// The limits of a timing check in femtoseconds, by argument.
using AnnotatedCheck = std::array<std::optional<int64_t>, 4>;

/// What annotation has changed, by the row of the table.
struct AnnotationState {
  std::map<uint32_t, AnnotatedTiming> paths, ports;
  std::map<uint32_t, AnnotatedTiming::Bank> gates;
  std::map<uint32_t, AnnotatedCheck> checks;
  std::map<uint32_t, std::optional<LabelValue>> specparams;
  std::vector<Table::Load> loads;
};

enum class AnnotationSeverity {
  /// The record has no effect (32.3).
  Warning,
  /// The design would run with a wrong delay. The file has no effect, and the
  /// compilation fails or the simulation stops.
  Error
};

/// `value` percent of `delay`, rounded to `precisionFs` (30.7.2).
inline std::optional<int64_t> percentOfDelay(int64_t delay,
                                             const ExactDecimal &percent,
                                             uint64_t precisionFs) {
  if (delay == AnnotatedTiming::unknown)
    return percent.significand == "0" ? 0 : delay;
  auto amount = parseDecimal(std::to_string(delay));
  ExactDecimal product = multiplyDecimal(*amount, percent);
  product.exponent10 = addDecimalOrder(product.exponent10, -2);
  return roundDelay(product, 1, precisionFs);
}

inline std::optional<int64_t> percentOfDelay(int64_t delay, unsigned percent,
                                             uint64_t precisionFs) {
  if (percent == 100)
    return delay;
  return percentOfDelay(delay, *parseDecimal(std::to_string(percent)),
                        precisionFs);
}

/// Names and dependencies depend on the design, never on the file. The
/// table owns the strings and must outlive the index.
struct AnnotationIndex {
  explicit AnnotationIndex(const Table &table) : table(table) {
    for (uint32_t i = 0; i != table.instances.size(); ++i) {
      byPath.emplace(table.instances[i].path, i);
      byType[table.instances[i].type].push_back(i);
    }
    auto list = [&](const auto &rows,
                    std::vector<std::vector<uint32_t>> &lists) {
      lists.resize(table.instances.size());
      for (uint32_t i = 0; i != rows.size(); ++i)
        lists[rows[i].instance].push_back(i);
    };
    list(table.paths, pathsOf);
    list(table.specparams, specparamsOf);
    list(table.ports, portsOf);
    list(table.checks, checksOf);
    if (!table.gates.empty())
      list(table.gates, gatesOf);
    for (const auto &net : table.nets)
      nets[{net.instance, net.name}].push_back(&net);
    for (const auto &part : table.selections)
      ranges[{part.port, part.select}] = &part;
  }

  /// The rows whose expressions name a specparam.
  struct Users {
    std::vector<uint32_t> specparams, paths, checks;
  };

  void findUsers() {
    if (!users.empty())
      return;
    users.resize(table.specparams.size());
    auto add = [&](const std::string &text, uint32_t row,
                   std::vector<uint32_t> Users::*list) {
      LabelExpression::forEachParameter(text, [&](uint32_t index) {
        if (index >= users.size())
          return;
        auto &rows = users[index].*list;
        if (rows.empty() || rows.back() != row)
          rows.push_back(row);
      });
    };
    for (uint32_t row = 0; row != table.specparams.size(); ++row)
      add(table.specparams[row].initializer, row, &Users::specparams);
    for (uint32_t row = 0; row != table.paths.size(); ++row) {
      for (const std::string &text : table.paths[row].delays)
        add(text, row, &Users::paths);
      for (const std::string &text : table.paths[row].pulse)
        add(text, row, &Users::paths);
    }
    for (uint32_t row = 0; row != table.checks.size(); ++row)
      for (const std::string &text : table.checks[row].limits)
        add(text, row, &Users::checks);
  }

  const Table &table;
  std::unordered_map<std::string_view, uint32_t> byPath;
  std::unordered_map<std::string_view, std::vector<uint32_t>> byType;
  std::vector<std::vector<uint32_t>> pathsOf, specparamsOf, portsOf, checksOf,
      gatesOf;
  std::vector<Users> users;
  using Key = std::pair<uint32_t, std::string_view>;
  std::map<Key, std::vector<const Table::Net *>> nets;
  std::map<Key, const Table::Selection *> ranges;
};

/// The reverse of Port::outer for checking only the chains touched by a call.
struct LoadIndex {
  explicit LoadIndex(const Table &table) {
    for (uint32_t row = 0; row != table.ports.size(); ++row)
      for (uint32_t outer : table.ports[row].outer)
        inner[outer].push_back(row);
  }
  std::unordered_map<uint32_t, std::vector<uint32_t>> inner;
};

/// Reports loads that would get a wrong delay (32.4.4): `report` gets the
/// severity, the position and the message.
template <typename IsDelayed, typename Report>
void checkLoads(const Table &table, const LoadIndex &index,
                const std::vector<Table::Load> &loads, IsDelayed delayed,
                Report report) {
  if (loads.empty())
    return;
  // The port and those of outer instances through which its signal comes.
  auto chainOf = [&](uint32_t port, bool inward = false) {
    std::vector<uint32_t> chain{port};
    for (size_t i = 0; i != chain.size(); ++i) {
      const auto *adjacent = &table.ports[chain[i]].outer;
      if (inward) {
        auto found = index.inner.find(chain[i]);
        if (found == index.inner.end())
          continue;
        adjacent = &found->second;
      }
      for (uint32_t row : *adjacent)
        if (std::find(chain.begin(), chain.end(), row) == chain.end())
          chain.push_back(row);
    }
    return chain;
  };
  for (const Table::Load &load : loads) {
    if (load.source == Table::none)
      continue;
    bool any = false;
    const Table::Port::Source *source = nullptr;
    for (uint32_t row : chainOf(load.port)) {
      any |= table.ports[row].anySource;
      for (const Table::Port::Source &candidate : table.ports[row].sources)
        if (candidate.port == load.source && !source)
          source = &candidate;
    }
    if (source && !source->sole)
      return report(AnnotationSeverity::Error, load.position,
                    "an SDF INTERCONNECT delay from one of several sources of "
                    "a net is not supported");
    if (!source && !any)
      // The delay then holds for all sources.
      report(AnnotationSeverity::Warning, load.position,
             "the source of this SDF INTERCONNECT is not on the net of its "
             "load");
  }
  // Each delay counts from the source, which a chain of two delays can't do.
  for (const Table::Load &load : loads) {
    if (!delayed(load.port))
      continue;
    for (bool inward : {false, true})
      for (uint32_t row : chainOf(load.port, inward))
        if (row != load.port && delayed(row))
          return report(AnnotationSeverity::Error, load.position,
                        "SDF delays to two ports along one connection are not "
                        "supported");
  }
}

template <typename Report>
void checkLoads(const Table &table, const std::vector<Table::Load> &loads,
                Report report) {
  if (!loads.empty())
    checkLoads(
        table, LoadIndex(table), loads,
        [&](uint32_t row) { return table.ports[row].delayed; }, report);
}

class Annotator {
public:
  /// What differs between the compiler and the runtime.
  class Host {
  public:
    virtual ~Host() = default;
    virtual void report(AnnotationSeverity severity, Position at,
                        const std::string &message) = 0;
    /// The timing of a path, port or check before annotation.
    virtual AnnotatedTiming pathTiming(uint32_t row) = 0;
    virtual AnnotatedTiming portTiming(uint32_t row) = 0;
    virtual AnnotatedCheck checkTimes(uint32_t row) = 0;
    virtual std::optional<AnnotatedTiming::Bank> gateTiming(uint32_t) {
      return std::nullopt;
    }
    /// Evaluates the delays of a primitive that name one of these specparams
    /// again. False if one has no known value.
    virtual bool updateGate(uint32_t, const std::set<uint32_t> &,
                            AnnotatedTiming::Bank &) {
      return true;
    }
  };

  struct Options {
    Table::Call call;
    /// The runtime uses the site in the table without copying its ports.
    const Table::Call *site = nullptr;
    /// Values committed by earlier calls. This call writes only its changes.
    const AnnotationState *previous = nullptr;
    std::string file;
    /// The call runs during simulation.
    bool late = false;
    /// Only find the ports that the file delays (`namedPorts`).
    bool collectPorts = false;
    /// Values that are not known at this corner of min:typ:max stay unknown.
    bool partial = false;
    std::string *log = nullptr;
  };

  struct Limits {
    uint64_t work = uint64_t{1} << 22;
    uint64_t updates = UINT64_MAX;
  };

  Annotator(AnnotationIndex &index, AnnotationState &state, Host &host,
            Limits limits)
      : table(index.table), index(index), state(state), host(host),
        limits(limits) {}

  std::set<uint32_t> namedPorts;
  std::map<uint32_t, std::set<std::string>> namedSelections;

  /// Applies the records in the order of the file (32.5). False after an
  /// error.
  bool annotate(const RecordFile &file, const Options &options) {
    call = &options;
    scaleFs = file.scaleFs;
    separator = file.separator();
    factor.reset();
    failed = false;
    if (!scaleFs)
      return invalid({}, "SDF annotation needs a TIMESCALE");
    if (!site().factor.empty()) {
      factor = parseDecimal(site().factor);
      if (!factor)
        return invalid({}, "invalid SDF scale factor");
    }
    size_t slash = options.file.find_last_of("/\\");
    basename = std::string_view(options.file);
    if (slash != std::string::npos)
      basename.remove_prefix(slash + 1);
    for (const RecordCell &cell : file.cells) {
      std::vector<uint32_t> instances = findCell(cell);
      if (instances.empty() && !failed && !cell.records.empty()) {
        logSkipped(cell.at, "CELL",
                   cell.instance.empty() ? cell.type : cell.instance);
        warn(cell.at, "this SDF CELL matches no instance");
      }
      for (const Record &record : cell.records) {
        if (failed || instances.empty())
          break;
        apply(record, instances);
      }
      if (failed)
        return false;
    }
    return !failed;
  }

  /// The value of a specparam after the labels so far.
  std::optional<LabelValue> specparamValue(uint32_t row) {
    if (row >= table.specparams.size())
      return std::nullopt;
    const Table::Specparam &specparam = table.specparams[row];
    auto parameter = [&](uint32_t index) { return specparamValue(index); };
    if (stale.erase(row)) {
      auto value = LabelExpression::evaluate(specparam.initializer, parameter);
      state.specparams[row] = value;
      return value;
    }
    if (auto found = state.specparams.find(row);
        found != state.specparams.end())
      return found->second;
    if (call && call->previous) {
      const auto &previous = call->previous->specparams;
      if (auto found = previous.find(row); found != previous.end())
        return found->second;
    }
    return LabelExpression::evaluate(specparam.value, parameter);
  }

private:
  using Bank = AnnotatedTiming::Bank;
  static constexpr int64_t unknown = AnnotatedTiming::unknown;
  using Field = std::optional<int64_t>;
  using Fields = std::array<Field, 12>;

  const Table::Call &site() const {
    return call->site ? *call->site : call->call;
  }

  static std::string diagnostic(std::string text) {
    if (text.size() > 200) {
      text.resize(197);
      text += "...";
    }
    for (char &ch : text)
      if (ch == '\n' || ch == '\r')
        ch = ' ';
    return text;
  }

  void warn(Position at, const std::string &message) {
    host.report(AnnotationSeverity::Warning, at, diagnostic(message));
  }
  bool invalid(Position at, const std::string &message) {
    failed = true;
    host.report(AnnotationSeverity::Error, at, diagnostic(message));
    return false;
  }

  bool charge(Position at, uint64_t amount = 1) {
    if (amount <= limits.work) {
      limits.work -= amount;
      return true;
    }
    return invalid(at, "SDF annotation exceeds the limit of its work");
  }
  bool chargeUpdate(Position at) {
    if (limits.updates) {
      --limits.updates;
      return true;
    }
    return invalid(at, "SDF annotation exceeds the limit of changed objects");
  }

  bool isInScope(const std::string &path) const {
    const std::string &scope = table.instances[site().scope].path;
    return path.compare(0, scope.size(), scope) == 0 &&
           (path.size() == scope.size() || path[scope.size()] == '.');
  }

  /// The instances of a CELL below the scope of the call (32.9).
  std::vector<uint32_t> findCell(const RecordCell &cell) {
    std::vector<uint32_t> result;
    if (cell.wildcard) {
      if (auto found = index.byType.find(cell.type);
          found != index.byType.end())
        for (uint32_t instance : found->second) {
          if (!charge(cell.at))
            return {};
          if (isInScope(table.instances[instance].path))
            result.push_back(instance);
        }
      return result;
    }
    uint32_t instance = site().scope;
    if (!cell.instance.empty()) {
      auto relative = normalizeInstance(cell.instance, separator);
      if (!relative) {
        invalid(cell.at, "invalid instance path in an SDF CELL");
        return {};
      }
      auto found =
          index.byPath.find(table.instances[instance].path + "." + *relative);
      // A path from the root is good if it stays inside the scope.
      if (found == index.byPath.end() && isInScope(*relative))
        found = index.byPath.find(*relative);
      if (found == index.byPath.end())
        return {};
      instance = found->second;
    }
    if (table.instances[instance].type == cell.type)
      result.push_back(instance);
    return result;
  }

  static std::string_view keyword(const Record &record) {
    switch (record.kind) {
    case Record::Kind::Cond:
    case Record::Kind::CondElse:
      return "IOPATH";
    case Record::Kind::Label:
      return "LABEL";
    case Record::Kind::TimingCheck:
      return "TIMINGCHECK";
    default:
      return record.name;
    }
  }

  void log(const Record &record, const std::string &target,
           const std::vector<AnnotationLogField> &fields) {
    if (call->log)
      appendAnnotationLogEntry(*call->log, basename, record.at.line,
                               record.at.column, keyword(record), target,
                               fields);
  }
  void logSkipped(Position at, std::string_view kind, std::string_view target) {
    if (call->log)
      appendAnnotationLogEntry(*call->log, basename, at.line, at.column, kind,
                               target, {}, /*skipped=*/true);
  }
  void addLogFields(std::vector<AnnotationLogField> &fields,
                    std::string_view name, const Fields &values, size_t count) {
    if (call->log)
      for (size_t i = 0; i != count; ++i)
        if (values[i])
          fields.push_back({name, i, std::to_string(*values[i]) + "fs"});
  }

  /// The number of the selected corner with the scale factor of the call.
  bool select(Position at, const RecordValue &value,
              std::optional<ExactDecimal> &number) {
    number = value.at(site().sourceCorner);
    if (!number || !factor)
      return true;
    if (!charge(at, decimalLimbCount(number->significand) *
                        decimalLimbCount(factor->significand)))
      return false;
    number = multiplyDecimal(*number, *factor);
    return true;
  }

  /// `value` in femtoseconds at the precision of an instance (3.14.1).
  bool round(Position at, const std::optional<ExactDecimal> &value,
             uint32_t instance, Field &result) {
    if (!value)
      return true;
    result = roundDelay(*value, scaleFs, table.instances[instance].precisionFs);
    if (!result && call->partial)
      result = unknown;
    return result || invalid(at, "this SDF delay is too large");
  }

  void apply(const Record &record, const std::vector<uint32_t> &instances) {
    using Kind = Record::Kind;
    // The inactive VPI corners only describe module paths (38.10).
    if (call->late && call->partial && record.isLoad())
      return;
    if (call->collectPorts && !record.isLoad())
      return;
    if (record.kind == Kind::Unsupported) {
      logSkipped(record.at, record.name, table.instances[instances[0]].path);
      warn(record.at, "SDF " + record.name + " is not supported");
      return;
    }
    if (record.kind == Kind::TimingCheck && call->late) {
      logSkipped(record.at, "TIMINGCHECK", table.instances[instances[0]].path);
      warn(record.at, "SDF " + record.name +
                          " cannot change a timing check during simulation");
      return;
    }
    Values values;
    for (const auto &[source, target] :
         {std::pair(&record.values, &values.values),
          std::pair(&record.reject, &values.reject),
          std::pair(&record.error, &values.error)})
      for (const RecordValue &value : *source) {
        if (record.kind == Kind::PathPulsePercent)
          // The scale factor is for times.
          target->push_back(value.at(site().sourceCorner));
        else if (!select(record.at, value, target->emplace_back()))
          return;
      }
    // With no value at this corner the connection keeps its net and
    // strength, even if a different corner specifies a delay (32.3).
    if (record.isLoad()) {
      auto absent = [](const auto &fields) {
        return std::none_of(
            fields.begin(), fields.end(),
            [](const auto &field) { return field.has_value(); });
      };
      if (absent(values.values) && absent(values.reject) &&
          absent(values.error))
        return;
    }
    bool matched = false, terminalsMatched = false;
    for (uint32_t instance : instances) {
      if (record.isLoad())
        matched |= applyLoad(record, values, instance);
      else if (record.kind == Kind::Label)
        matched |= applyLabel(record, values, instance);
      else if (record.kind == Kind::TimingCheck)
        matched |= applyCheck(record, values, instance);
      else
        matched |= applyPath(record, values, instance, terminalsMatched);
      if (failed)
        return;
    }
    // applyLoad explains itself.
    if (matched || record.isLoad())
      return;
    logSkipped(record.at, keyword(record), table.instances[instances[0]].path);
    std::string message = "SDF " + std::string(keyword(record));
    if (record.kind == Kind::Label)
      message += " '" + record.name + "' matches no specparam";
    else if (record.kind == Kind::TimingCheck)
      message = "SDF " + record.name + " matches no timing check";
    else if (record.kind == Kind::Device)
      message += (record.output ? " '" + spell(record.output) + "'" : "") +
                 " matches no module path or supported primitive";
    else if (terminalsMatched && record.kind == Kind::Cond)
      message = "this SDF condition matches no module path from '" +
                spell(record.input) + "' to '" + spell(record.output) + "'";
    else
      message += " matches no module path";
    warn(record.at, message);
  }

  static std::string spell(const std::optional<RecordPort> &port) {
    return port ? port->name + port->select : std::string();
  }

  /// The numbers of a record at the selected corner.
  struct Values {
    std::vector<std::optional<ExactDecimal>> values, reject, error;
  };

  static bool names(const std::optional<RecordPort> &port,
                    const std::string &name, const Table::Terminal &terminal) {
    return !port || (name == terminal.name && port->select == terminal.select);
  }

  // A LABEL can change a constant in the source condition between two
  // records (32.4.3, 32.5). A name still matches its own spelling.
  bool matchesGuard(uint32_t instance, const std::string &guard,
                    const PathCondition::Expression &condition) {
    return PathCondition::matches(
        guard, condition,
        [&](std::string_view name) -> std::optional<std::string> {
          for (uint32_t row : index.specparamsOf[instance]) {
            if (table.specparams[row].name != name)
              continue;
            auto value = specparamValue(row);
            if (!value || value->isReal())
              return std::nullopt;
            std::string bits(value->width(), '0');
            for (unsigned i = 0; i != value->width(); ++i)
              if (value->bit(i))
                bits[value->width() - 1 - i] = '1';
            return PathCondition::constant(std::move(bits), value->isSigned());
          }
          return std::nullopt;
        });
  }

  bool applyPath(const Record &record, const Values &values, uint32_t instance,
                 bool &terminalsMatched) {
    using Kind = Record::Kind;
    const std::string input =
        record.input ? unescapeName(record.input->name) : std::string();
    std::string output =
        record.output ? unescapeName(record.output->name) : std::string();
    bool whole = !record.output;
    if (record.kind == Kind::Device && record.output) {
      // DEVICE can name a submodule or one of its outputs (Table 32-1).
      if (auto row = findPort(instance, *record.output)) {
        instance = table.ports[*row].instance;
        output = table.ports[*row].name;
      } else if (auto path =
                     normalizeInstance(record.output->name, separator)) {
        auto child =
            index.byPath.find(table.instances[instance].path + "." + *path);
        if (child != index.byPath.end() && record.output->select.empty()) {
          instance = child->second;
          whole = true;
        }
      }
    }
    const uint32_t edge = !record.input                               ? 0
                          : record.input->edge == RecordEdge::Posedge ? 1
                          : record.input->edge == RecordEdge::Negedge ? 2
                          : record.input->edge == RecordEdge::None    ? 0
                                                                      : 3;
    bool matched = false;
    for (uint32_t row : index.pathsOf[instance]) {
      if (!charge(record.at))
        return false;
      const Table::Path &path = table.paths[row];
      if (!names(record.input, input, path.input) ||
          (!whole && !names(record.output, output, path.output)) ||
          (edge && edge != path.edge))
        continue;
      terminalsMatched = true;
      // COND names the path with that condition and CONDELSE the ifnone path
      // (Table 32-1).
      if ((record.kind == Kind::CondElse && path.condition != 2) ||
          (record.kind == Kind::Cond &&
           (path.condition != 1 ||
            !matchesGuard(instance, path.guard, record.condition))))
        continue;
      if (!chargeUpdate(record.at))
        return false;
      matched = true;
      if (path.disabled)
        continue;
      auto found = state.paths.find(row);
      if (found == state.paths.end())
        found = state.paths.emplace(row, host.pathTiming(row)).first;
      std::vector<AnnotationLogField> fields;
      if (!setTiming(record, values, instance, found->second, fields))
        return false;
      log(record, table.instances[instance].path, fields);
    }
    if (!matched && record.kind == Kind::Device && !index.gatesOf.empty()) {
      // Table 32-1 falls back to primitives only without a specify path.
      for (uint32_t row : index.gatesOf[instance]) {
        const Table::Gate &gate = table.gates[row];
        if (!whole && (gate.output != output || !record.output->select.empty()))
          continue;
        matched = true;
        if (!chargeUpdate(record.at))
          return false;
        // A record without a value changes nothing (32.3).
        if (std::none_of(values.values.begin(), values.values.end(),
                         [](const auto &value) { return value.has_value(); })) {
          log(record, table.instances[instance].path + "." + gate.output, {});
          continue;
        }
        auto found = state.gates.find(row);
        if (found == state.gates.end()) {
          auto original = host.gateTiming(row);
          if (!original) {
            warn(record.at, "SDF DEVICE cannot change the delay of the "
                            "primitive driving '" +
                                gate.output + "'");
            continue;
          }
          found = state.gates.emplace(row, *original).first;
        }
        // Only the first three values count for a gate (28.16, 32.8).
        Fields times;
        const size_t count =
            std::min<size_t>(gate.turnOff ? 3 : 2, values.values.size());
        for (size_t i = 0; i != count; ++i)
          if (!round(record.at, values.values[i], instance, times[i]))
            return false;
        if (count == 1)
          times[1] = times[0];
        if (gate.turnOff && count < 3 && times[0] && times[1])
          times[2] = std::min(*times[0], *times[1]);
        if (!update(record, found->second, times))
          return false;
        if (!gate.turnOff)
          found->second[2] = std::min(found->second[0], found->second[1]);
        std::vector<AnnotationLogField> fields;
        addLogFields(fields, "value", times, count);
        log(record, table.instances[instance].path + "." + gate.output, fields);
      }
    }
    return matched;
  }

  /// The twelve values of 1, 2, 3, 6 or 12. A missing value makes each one that
  /// depends on it missing, and so does an `unknown` one, unless the values are
  /// increments: -1 fs is a valid increment.
  static Fields expand(const Fields &values, size_t count, bool increments) {
    auto pick = [increments](bool larger) {
      return [larger, increments](Field a, Field b) -> Field {
        if (!a || !b)
          return std::nullopt;
        if (!increments && (*a == unknown || *b == unknown))
          return unknown;
        return larger ? std::max(*a, *b) : std::min(*a, *b);
      };
    };
    return timing::expandPathDelays(values.data(), count, pick(false),
                                    pick(true));
  }

  /// The delays and limits of `record` in `timing` (32.5 to 32.7).
  bool setTiming(const Record &record, const Values &values, uint32_t instance,
                 AnnotatedTiming &timing,
                 std::vector<AnnotationLogField> &fields) {
    const uint64_t precisionFs = table.instances[instance].precisionFs;
    if (record.isPulse()) {
      const bool percent = record.kind == Record::Kind::PathPulsePercent;
      for (size_t i = 0; i != 2; ++i) {
        const auto &limit = values.values[i];
        if (!limit)
          continue;
        Bank &bank = i == 0 ? timing.reject : timing.error;
        Field ticks;
        if (!percent && !round(record.at, limit, instance, ticks))
          return false;
        for (size_t j = 0; j != bank.size(); ++j) {
          const int64_t delay = timing.delays[j];
          // No limit exceeds the delay at this point of the file.
          bank[j] =
              percent
                  ? percentOfDelay(delay, *limit, precisionFs).value_or(unknown)
              : delay == unknown ? unknown
                                 : std::min(*ticks, delay);
        }
        timing.limits |= uint32_t{0xfff} << (12 * i);
        if (call->log)
          fields.push_back(
              {percent  ? "percent"
               : i == 0 ? "reject"
                        : "error",
               percent ? i : 0,
               percent ? record.values[i].spellings[record.values[i].triple
                                                        ? site().sourceCorner
                                                        : 1]
                       : std::to_string(*ticks) + "fs"});
      }
      return checkLimits(record, timing);
    }
    const size_t count = values.values.size();
    Fields delays, reject, error;
    for (size_t i = 0; i != count; ++i) {
      if (!round(record.at, values.values[i], instance, delays[i]))
        return false;
      if (record.explicitLimits & (1u << i)) {
        if (!round(record.at, values.reject[i], instance, reject[i]) ||
            !round(record.at, values.error[i], instance, error[i]))
          return false;
      }
    }
    addLogFields(fields, "value", delays, count);
    addLogFields(fields, "reject", reject, count);
    addLogFields(fields, "error", error, count);
    for (size_t i = 0; i != count; ++i)
      if (!(record.explicitLimits & (1u << i)) && delays[i]) {
        reject[i] = scale(*delays[i], table.rejectPercent, precisionFs);
        error[i] = scale(*delays[i], table.errorPercent, precisionFs);
      }
    // Table 32-4 expands an increment before the addition, also for the x and z
    // transitions. A missing value keeps what was there before (32.3).
    if (!update(record, timing.delays,
                expand(delays, count, record.increment)) ||
        !update(record, timing.reject, expand(reject, count, record.increment),
                &timing.limits, 0) ||
        !update(record, timing.error, expand(error, count, record.increment),
                &timing.limits, 12))
      return false;
    return checkLimits(record, timing);
  }

  /// `percent` percent of a delay or an increment.
  static int64_t scale(int64_t delay, unsigned percent, uint64_t precisionFs) {
    // An increment of -1 fs is not `unknown`.
    if (delay >= 0)
      return percentOfDelay(delay, percent, precisionFs).value_or(unknown);
    if (percent == 100)
      return delay;
    auto product = multiplyDecimal(*parseDecimal(std::to_string(delay)),
                                   *parseDecimal(std::to_string(percent)));
    product.exponent10 = addDecimalOrder(product.exponent10, -2);
    return roundDelay(product, 1, precisionFs).value_or(unknown);
  }

  bool update(const Record &record, Bank &bank, const Fields &values,
              uint32_t *limitBits = nullptr, unsigned shift = 0) {
    for (size_t i = 0; i != bank.size(); ++i) {
      if (!values[i])
        continue;
      if (limitBits)
        *limitBits |= 1u << (shift + i);
      if (!record.increment) {
        bank[i] = *values[i];
        continue;
      }
      if (bank[i] == unknown)
        continue;
      if (*values[i] > INT64_MAX - bank[i]) {
        if (!call->partial)
          return invalid(record.at, "SDF INCREMENT makes the delay too large");
        bank[i] = unknown;
        continue;
      }
      // A negative delay is 0 (30.5.1).
      bank[i] = *values[i] < -bank[i] ? 0 : bank[i] + *values[i];
    }
    return true;
  }

  bool checkLimits(const Record &record, const AnnotatedTiming &timing) {
    for (size_t i = 0; i != timing.reject.size(); ++i)
      if (timing.reject[i] != unknown && timing.error[i] != unknown &&
          timing.reject[i] > timing.error[i] && !call->partial)
        return invalid(record.at,
                       "this SDF reject limit is larger than the error limit");
    return true;
  }

  /// Resolve hierarchy before looking up a port or net (32.4.4).
  std::optional<std::string> localName(uint32_t &instance,
                                       const RecordPort &name) {
    std::string_view text = name.name;
    size_t split = std::string_view::npos;
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\\')
        ++i;
      else if (text[i] == separator || text[i] == '.')
        split = i;
    }
    if (split != std::string_view::npos) {
      auto relative = normalizeInstance(text.substr(0, split), separator);
      if (!relative || relative->empty())
        return std::nullopt;
      auto found =
          index.byPath.find(table.instances[instance].path + "." + *relative);
      if (found == index.byPath.end())
        return std::nullopt;
      instance = found->second;
      text.remove_prefix(split + 1);
    }
    return unescapeName(text);
  }

  std::optional<uint32_t> findPort(uint32_t instance, const RecordPort &name) {
    auto port = localName(instance, name);
    if (port)
      for (uint32_t row : index.portsOf[instance]) {
        if (!charge({}))
          return std::nullopt;
        if (table.ports[row].name == *port)
          return row;
      }
    return std::nullopt;
  }

  bool skipLoad(const Record &record, const std::string &message) {
    logSkipped(record.at, record.name, spell(record.output));
    warn(record.at, message);
    return false;
  }

  bool applyLoad(const Record &record, const Values &values,
                 uint32_t instance) {
    auto row = findPort(instance, *record.output);
    if (!row && record.kind == Record::Kind::NetDelay) {
      auto name = localName(instance, *record.output);
      if (name) {
        auto loads = index.nets.find({instance, *name});
        if (loads != index.nets.end()) {
          bool reached = false;
          for (const Table::Net *net : loads->second) {
            if (failed || !charge(record.at))
              return false;
            auto select = loadSelect(record, *net, record.output->select);
            if (!select)
              continue;
            reached = true;
            applyPort(record, values, instance, net->port, *select);
          }
          if (!reached && !failed)
            return skipLoad(record, "SDF NETDELAY cannot apply port select '" +
                                        spell(record.output) + "'");
          return !failed;
        }
      }
    }
    return applyPort(record, values, instance, row, record.output->select);
  }

  /// The select of a load port that names the bits which `select` names in the
  /// net on it. None if it names none of them.
  std::optional<std::string> loadSelect(const Record &record,
                                        const Table::Net &net,
                                        const std::string &select) {
    if (select.empty())
      return select;
    using Range = Table::Net::Range;
    auto width = [](const Range &range) {
      return (std::abs(int64_t(int32_t(range.left)) - int32_t(range.right)) +
              1) *
             range.stride;
    };
    const int64_t left = int32_t(net.net.left), right = int32_t(net.net.right);
    int64_t first = 0, last = 0;
    const char *end = select.data() + select.size() - 1;
    auto parsed = std::from_chars(select.data() + 1, end, first);
    last = first;
    if (parsed.ptr != end)
      std::from_chars(parsed.ptr + 1, end, last);
    int64_t low =
                (left >= right ? last - right : right - last) * net.net.stride,
            high = (left >= right ? first - right : right - first) *
                       net.net.stride +
                   net.net.stride;
    if (low < 0 || low >= high || high > width(net.net))
      return std::nullopt;
    // Only copies of the sign can follow the bits of the net.
    if (high == width(net.net) || high > net.bits)
      high = net.bits;
    if (low >= high)
      return std::nullopt;
    if (low == 0 && high == width(net.load))
      return std::string();
    const int64_t stride = net.load.stride;
    if (low % stride || high % stride) {
      invalid(record.at, "SDF NETDELAY cannot delay only the bits '" +
                             spell(record.output) + "' of port '" +
                             table.ports[net.port].name + "'");
      return std::nullopt;
    }
    auto index = [&](int64_t offset) {
      const int64_t base = int32_t(net.load.right);
      return std::to_string(int32_t(net.load.left) >= base ? base + offset
                                                           : base - offset);
    };
    low = low / stride;
    high = high / stride - 1;
    return "[" + index(high) + (low == high ? "" : ":" + index(low)) + "]";
  }

  bool applyPort(const Record &record, const Values &values, uint32_t instance,
                 std::optional<uint32_t> row, const std::string &select) {
    if (failed)
      return false;
    auto skip = [&](const std::string &message) {
      return skipLoad(record, message);
    };
    if (!row || table.ports[*row].direction == Table::Port::Output)
      return skip("SDF " + record.name + " names no input port '" +
                  spell(record.output) + "'");
    const Table::Port &port = table.ports[*row];
    const Table::Instance &owner = table.instances[port.instance];
    if (!port.connected)
      return skip("port '" + spell(record.output) + "' of this SDF " +
                  record.name + " is not connected");
    if (!port.supported)
      return invalid(record.at, "an SDF interconnect delay needs an input port "
                                "of an integral type");
    auto range = index.ranges.find({*row, select});
    uint32_t first = *row, last = *row;
    if (range != index.ranges.end()) {
      first = range->second->first;
      last = range->second->last;
    }
    if (call->collectPorts) {
      namedPorts.insert(*row);
      if (!select.empty())
        namedSelections[*row].insert(select);
      for (uint32_t part = first; part <= last; ++part)
        namedPorts.insert(part);
      return true;
    }
    auto planned = [&](uint32_t part) {
      return std::binary_search(site().ports.begin(), site().ports.end(), part);
    };
    if (call->late && (!site().knownFile || !port.separate || !planned(*row) ||
                       !planned(first) || !planned(last)))
      return invalid(record.at, "SDF delays port '" + owner.path + "." +
                                    port.name + "', but the file " +
                                    (site().knownFile ? "had other contents"
                                                      : "could not be read") +
                                    " when the design was compiled");
    if (!select.empty() && range == index.ranges.end())
      return skip("SDF " + record.name + " cannot apply port select '" +
                  spell(record.output) + "'");
    Table::Load load;
    load.port = *row;
    load.position = call->file + ":" + std::to_string(record.at.line) + ":" +
                    std::to_string(record.at.column);
    if (record.input) {
      auto source = findPort(instance, *record.input);
      if (failed)
        return false;
      if (source && table.ports[*source].direction != Table::Port::Input)
        load.source = *source;
      else
        // The delay then holds for all sources (32.4.4).
        warn(record.at, "SDF INTERCONNECT names no output port '" +
                            spell(record.input) + "'");
    }
    state.loads.push_back(std::move(load));
    std::vector<AnnotationLogField> fields;
    for (uint32_t part = first; part <= last; ++part) {
      if (!chargeUpdate(record.at))
        return false;
      auto found = state.ports.find(part);
      if (found == state.ports.end())
        found = state.ports.emplace(part, host.portTiming(part)).first;
      fields.clear();
      if (!setTiming(record, values, port.instance, found->second, fields))
        return false;
    }
    log(record, owner.path + "." + port.name + select, fields);
    return true;
  }

  static uint32_t transitionsOf(RecordEdge edge) {
    switch (edge) {
    case RecordEdge::Posedge:
      return 0x23;
    case RecordEdge::Negedge:
      return 0x1c;
    case RecordEdge::ZeroOne:
      return 0x01;
    case RecordEdge::ZeroZ:
      return 0x02;
    case RecordEdge::OneZero:
      return 0x04;
    case RecordEdge::OneZ:
      return 0x08;
    case RecordEdge::ZZero:
      return 0x10;
    case RecordEdge::ZOne:
      return 0x20;
    case RecordEdge::None:
      break;
    }
    return 0;
  }

  /// Table 32-2: the limit of an SDF check that sets the argument `slot` of a
  /// SystemVerilog check, or none.
  static std::optional<size_t> limitOf(CheckKind from, Table::Check::Kind to,
                                       size_t slot) {
    using SV = Table::Check::Kind;
    struct Entry {
      CheckKind from;
      SV to;
      size_t slot, limit;
    };
    static constexpr Entry entries[] = {
        {CheckKind::Setup, SV::Setup, 2, 0},
        {CheckKind::Setup, SV::SetupHold, 2, 0},
        {CheckKind::Hold, SV::Hold, 2, 0},
        {CheckKind::Hold, SV::SetupHold, 3, 0},
        {CheckKind::SetupHold, SV::Setup, 2, 0},
        {CheckKind::SetupHold, SV::Hold, 2, 1},
        {CheckKind::SetupHold, SV::SetupHold, 2, 0},
        {CheckKind::SetupHold, SV::SetupHold, 3, 1},
        {CheckKind::Recovery, SV::Recovery, 2, 0},
        {CheckKind::Recovery, SV::RecRem, 2, 0},
        {CheckKind::Removal, SV::Removal, 2, 0},
        {CheckKind::Removal, SV::RecRem, 3, 0},
        {CheckKind::Recrem, SV::Recovery, 2, 0},
        {CheckKind::Recrem, SV::Removal, 2, 1},
        {CheckKind::Recrem, SV::RecRem, 2, 0},
        {CheckKind::Recrem, SV::RecRem, 3, 1},
        {CheckKind::Skew, SV::Skew, 2, 0},
        {CheckKind::Skew, SV::TimeSkew, 2, 0},
        {CheckKind::BidirectSkew, SV::FullSkew, 2, 0},
        {CheckKind::BidirectSkew, SV::FullSkew, 3, 1},
        {CheckKind::Width, SV::Width, 1, 0},
        {CheckKind::Period, SV::Period, 1, 0},
        {CheckKind::NoChange, SV::NoChange, 2, 0},
        {CheckKind::NoChange, SV::NoChange, 3, 1},
    };
    for (const Entry &entry : entries)
      if (entry.from == from && entry.to == to && entry.slot == slot)
        return entry.limit;
    return std::nullopt;
  }

  /// A record without a condition matches each check, one with a condition only
  /// the same condition (32.4.2).
  static bool conditionMatches(const std::string &source,
                               const PathCondition::Expression &condition) {
    return condition.empty() || PathCondition::matches(source, condition);
  }

  static bool eventMatches(const Table::Check::Event &event,
                           const RecordEvent &record) {
    return names(record.port, unescapeName(record.port.name), event.terminal) &&
           conditionMatches(event.condition, record.condition) &&
           (record.port.edge == RecordEdge::None ||
            transitionsOf(record.port.edge) == event.transitions);
  }

  bool applyCheck(const Record &record, const Values &values,
                  uint32_t instance) {
    const RecordCheck &source = *record.check;
    bool matched = false;
    for (uint32_t row : index.checksOf[instance]) {
      if (!charge(record.at))
        return false;
      const Table::Check &check = table.checks[row];
      if (check.events.size() < source.events.size())
        continue;
      // SDF names the data event of SETUP, HOLD and SETUPHOLD first and the
      // reference event of the others. In SystemVerilog the reference event is
      // the first one except in $setup.
      const bool dataFirst = source.kind == CheckKind::Setup ||
                             source.kind == CheckKind::Hold ||
                             source.kind == CheckKind::SetupHold;
      const bool swap = source.events.size() == 2 &&
                        dataFirst != (check.kind == Table::Check::Kind::Setup);
      bool matches = conditionMatches(check.timestamp, source.timestamp) &&
                     conditionMatches(check.timecheck, source.timecheck);
      for (size_t i = 0; i != source.events.size(); ++i)
        matches = matches && eventMatches(check.events[swap ? 1 - i : i],
                                          source.events[i]);
      if (!matches)
        continue;
      Fields times;
      bool hasLimit = false;
      for (size_t slot = 0; slot != 4; ++slot)
        if (auto limit = limitOf(source.kind, check.kind, slot)) {
          hasLimit = true;
          if (!round(record.at, values.values[*limit], instance, times[slot]))
            return false;
        }
      if (!hasLimit)
        continue;
      if (!chargeUpdate(record.at))
        return false;
      matched = true;
      AnnotatedCheck &target = checkState(row);
      for (size_t slot = 0; slot != target.size(); ++slot)
        if (times[slot])
          target[slot] = times[slot];
      std::vector<AnnotationLogField> fields;
      addLogFields(fields, "value", times, 4);
      log(record, table.instances[instance].path, fields);
    }
    return matched;
  }

  AnnotatedCheck &checkState(uint32_t row) {
    auto found = state.checks.find(row);
    if (found == state.checks.end())
      found = state.checks.emplace(row, host.checkTimes(row)).first;
    return found->second;
  }

  bool applyLabel(const Record &record, const Values &values,
                  uint32_t instance) {
    const std::string name = unescapeName(record.name);
    bool matched = false;
    for (uint32_t row : index.specparamsOf[instance]) {
      if (!charge(record.at))
        return false;
      if (table.specparams[row].name != name)
        continue;
      matched = true;
      Fields femtoseconds;
      if (!values.values[0])
        continue;
      if (!round(record.at, values.values[0], instance, femtoseconds[0]) ||
          !chargeUpdate(record.at) ||
          !setSpecparam(record, row, *femtoseconds[0]))
        return false;
      std::vector<AnnotationLogField> fields;
      addLogFields(fields, "value", femtoseconds, 1);
      log(record, table.instances[instance].path + "." + name, fields);
    }
    return matched;
  }

  bool setSpecparam(const Record &record, uint32_t row, int64_t femtoseconds) {
    const Table::Specparam &specparam = table.specparams[row];
    auto noValue = [&](const std::string &what) {
      return call->partial ||
             invalid(record.at,
                     what + " has no known value after this SDF LABEL");
    };
    auto old = specparamValue(row);
    if (!old && !record.increment)
      // Only the type matters.
      old = LabelExpression::evaluate(
          specparam.type, [](uint32_t) { return std::optional<LabelValue>(); });
    std::optional<LabelValue> value;
    if (old)
      value = sdf::applyLabel(*old, femtoseconds,
                              table.instances[specparam.instance].unitFs,
                              record.increment);
    if (!value && !noValue("specparam '" + specparam.name + "'"))
      return false;
    index.findUsers();
    // An initializer that names a changed specparam has a new value, also after
    // a LABEL of its own.
    std::set<uint32_t> changed;
    std::vector<uint32_t> pending{row};
    while (!pending.empty()) {
      uint32_t next = pending.back();
      pending.pop_back();
      if (!changed.insert(next).second)
        continue;
      if (!charge(record.at))
        return false;
      if (call->late && table.specparams[next].fixed)
        return invalid(record.at, "SDF LABEL cannot change specparam '" +
                                      table.specparams[next].name +
                                      "' during simulation: it is used outside "
                                      "of module path delays");
      const auto &list = index.users[next].specparams;
      pending.insert(pending.end(), list.begin(), list.end());
    }
    stale = changed;
    stale.erase(row);
    state.specparams[row] = std::move(value);
    std::set<uint32_t> paths, checks;
    for (uint32_t parameter : changed) {
      // At the start any part of the design can read a specparam. Later only
      // path delays do, which updatePath computes.
      if (!specparamValue(parameter) && !call->late &&
          !noValue("specparam '" + table.specparams[parameter].name + "'"))
        return false;
      paths.insert(index.users[parameter].paths.begin(),
                   index.users[parameter].paths.end());
      checks.insert(index.users[parameter].checks.begin(),
                    index.users[parameter].checks.end());
    }
    for (uint32_t path : paths)
      if (!charge(record.at) ||
          (!updatePath(path, changed) && !noValue("a path delay")))
        return false;
    for (uint32_t check : checks)
      if (!charge(record.at) ||
          (!updateCheck(check, changed) && !noValue("a timing check limit")))
        return false;
    // The expression of a primitive delay replaces the value of an earlier
    // DEVICE, too (32.4.3, 32.5).
    for (auto &[row, times] : state.gates)
      if (!charge(record.at) || (!host.updateGate(row, changed, times) &&
                                 !noValue("a primitive delay")))
        return false;
    return true;
  }

  static bool dependsOn(const std::string &expression,
                        const std::set<uint32_t> &names) {
    bool found = false;
    LabelExpression::forEachParameter(
        expression, [&](uint32_t index) { found |= names.count(index) != 0; });
    return found;
  }

  std::optional<int64_t> evaluateTime(const std::string &expression,
                                      uint32_t instance, bool isDelay) {
    auto value = LabelExpression::evaluate(
        expression, [&](uint32_t index) { return specparamValue(index); });
    const Table::Instance &owner = table.instances[instance];
    return value ? labelFemtoseconds(*value, owner.unitFs, owner.precisionFs,
                                     isDelay)
                 : std::nullopt;
  }

  /// Computes what depends on `changed` again. False if a value is unknown.
  bool updatePath(uint32_t row, const std::set<uint32_t> &changed) {
    const Table::Path &path = table.paths[row];
    if (path.disabled)
      return true;
    auto found = state.paths.find(row);
    if (found == state.paths.end())
      found = state.paths.emplace(row, host.pathTiming(row)).first;
    AnnotatedTiming &timing = found->second;
    const uint64_t precisionFs = table.instances[path.instance].precisionFs;
    const size_t count = path.delays.size();
    if (timing::isPathDelayCount(count)) {
      std::array<bool, 12> given{};
      Fields values;
      for (size_t i = 0; i != count; ++i) {
        given[i] = dependsOn(path.delays[i], changed);
        values[i] =
            evaluateTime(path.delays[i], path.instance, true).value_or(unknown);
      }
      auto either = [](bool a, bool b) { return a || b; };
      const auto mask =
          timing::expandPathDelays(given.data(), count, either, either);
      const Fields delays = expand(values, count, /*increments=*/false);
      for (size_t i = 0; i != mask.size(); ++i) {
        if (!mask[i])
          continue;
        timing.delays[i] = *delays[i];
        // The default limits follow the delay (30.7.2).
        if (!path.ownPulse && !(timing.limits & (1u << i)))
          timing.reject[i] =
              percentOfDelay(*delays[i], table.rejectPercent, precisionFs)
                  .value_or(unknown);
        if (!path.ownPulse && !(timing.limits & (1u << (12 + i))))
          timing.error[i] =
              percentOfDelay(*delays[i], table.errorPercent, precisionFs)
                  .value_or(unknown);
      }
    }
    for (size_t limit = 0; limit != path.pulse.size(); ++limit) {
      if (!dependsOn(path.pulse[limit], changed))
        continue;
      const int64_t value = evaluateTime(path.pulse[limit], path.instance, true)
                                .value_or(unknown);
      Bank &bank = limit == 0 ? timing.reject : timing.error;
      for (size_t i = 0; i != bank.size(); ++i)
        if (!(timing.limits & (1u << (12 * limit + i))))
          bank[i] = value;
    }
    for (size_t i = 0; i != timing.error.size(); ++i)
      if (timing.error[i] != unknown)
        timing.error[i] = std::max(timing.error[i], timing.reject[i]);
    return timing.isKnown();
  }

  bool updateCheck(uint32_t row, const std::set<uint32_t> &changed) {
    AnnotatedCheck &times = checkState(row);
    bool known = true;
    for (size_t slot = 0; slot != times.size(); ++slot) {
      const std::string &limit = table.checks[row].limits[slot];
      if (!dependsOn(limit, changed))
        continue;
      times[slot] = evaluateTime(limit, table.checks[row].instance, false);
      known &= times[slot].has_value();
    }
    return known;
  }

  const Table &table;
  AnnotationIndex &index;
  AnnotationState &state;
  Host &host;
  Limits limits;
  /// Specparams that have to be computed from their initializers again.
  std::set<uint32_t> stale;

  const Options *call = nullptr;
  std::optional<ExactDecimal> factor;
  std::string_view basename;
  uint64_t scaleFs = 0;
  char separator = '/';
  bool failed = false;
};

} // namespace talos::sdf

#endif
