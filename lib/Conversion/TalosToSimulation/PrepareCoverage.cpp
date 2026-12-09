//===- PrepareCoverage.cpp - Build the native coverage schema -------------===//
//
// The talos-sim-prepare-coverage pass and CoveragePreparation::run(), which
// calls the phases in order (CoveragePreparation.h lists the files that hold
// them); the coverage configuration, directives and prefix maps, the scope
// inventory and the schema's serialization; and the helpers several files
// call.
//
//===----------------------------------------------------------------------===//

#include "talos/Conversion/TalosToSimulation.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "talos/Runtime/StableHash.h"

#include "CoveragePreparation.h"
#include "LowerUnit.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallBitVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMPREPARECOVERAGEPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

class TalosSimPrepareCoveragePass
    : public impl::TalosSimPrepareCoveragePassBase<
          TalosSimPrepareCoveragePass> {
public:
  void runOnOperation() override;
};

struct ActiveDirective {
  uint32_t beginLine = 0;
  std::string reason;
};

static std::string normalizeSeparators(StringRef path) {
  std::string result = path.str();
  std::replace(result.begin(), result.end(), '\\', '/');
  while (StringRef(result).starts_with("./"))
    result.erase(0, 2);
  return result;
}

static std::optional<unsigned> coverageMetricIndex(StringRef name) {
  if (name == "line")
    return 0;
  if (name == "toggle")
    return 1;
  if (name == "functional")
    return 2;
  if (name == "assertion")
    return 3;
  if (name == "fsm")
    return 4;
  return std::nullopt;
}

/// Match a coverage glob. A single star and question mark stay within one
/// file or hierarchy component; a double star may cross component separators.
static bool matchCoverageGlob(StringRef pattern, StringRef value,
                              char separator) {
  SmallVector<uint8_t> previous(value.size() + 1, 0);
  SmallVector<uint8_t> current(value.size() + 1, 0);
  previous[0] = 1;
  for (size_t patternIndex = 0; patternIndex < pattern.size();) {
    std::fill(current.begin(), current.end(), 0);
    const bool globStar = pattern[patternIndex] == '*' &&
                          patternIndex + 1 < pattern.size() &&
                          pattern[patternIndex + 1] == '*';
    const char token = pattern[patternIndex];
    patternIndex += globStar ? 2 : 1;
    if (token == '*') {
      current[0] = previous[0];
      for (size_t valueIndex = 1; valueIndex <= value.size(); ++valueIndex) {
        const bool mayConsume = globStar || value[valueIndex - 1] != separator;
        current[valueIndex] =
            previous[valueIndex] || (mayConsume && current[valueIndex - 1]);
      }
    } else {
      for (size_t valueIndex = 1; valueIndex <= value.size(); ++valueIndex)
        current[valueIndex] =
            previous[valueIndex - 1] &&
            ((token == '?' && value[valueIndex - 1] != separator) ||
             token == value[valueIndex - 1]);
    }
    previous.swap(current);
  }
  return previous[value.size()];
}

static FailureOr<CoverageConfiguration>
parseCoverageConfiguration(ModuleOp module) {
  CoverageConfiguration configuration;
  auto text = cov::get<cov::Config>(module);
  if (!text)
    return configuration;

  llvm::Expected<llvm::json::Value> parsed = llvm::json::parse(text.getValue());
  if (!parsed) {
    module.emitError("invalid coverage configuration: ")
        << llvm::toString(parsed.takeError());
    return failure();
  }
  llvm::json::Object *root = parsed->getAsObject();
  if (!root) {
    module.emitError("coverage configuration root must be an object");
    return failure();
  }
  for (const auto &field : *root) {
    if (field.first != "include" && field.first != "exclude") {
      module.emitError("unknown coverage configuration field '")
          << field.first.str() << "'";
      return failure();
    }
  }

  auto parseRules = [&](StringRef group,
                        SmallVectorImpl<CoverageRule> &rules) -> LogicalResult {
    const llvm::json::Value *records = root->get(group);
    if (!records)
      return success();
    const llvm::json::Array *array = records->getAsArray();
    if (!array) {
      module.emitError("coverage '") << group << "' must be an array";
      return failure();
    }
    for (const llvm::json::Value &entry : *array) {
      const llvm::json::Object *record = entry.getAsObject();
      if (!record) {
        module.emitError("coverage '") << group << "' entries must be objects";
        return failure();
      }
      for (const auto &field : *record) {
        if (field.first != "metrics" && field.first != "file" &&
            field.first != "hierarchy" && field.first != "reason") {
          module.emitError("unknown coverage rule field '")
              << field.first.str() << "'";
          return failure();
        }
      }

      CoverageRule rule;
      if (const llvm::json::Value *metrics = record->get("metrics")) {
        const llvm::json::Array *list = metrics->getAsArray();
        if (!list || list->empty()) {
          module.emitError("coverage rule metrics must be a nonempty array");
          return failure();
        }
        rule.metrics.reset();
        llvm::StringSet<> seen;
        for (const llvm::json::Value &metricValue : *list) {
          std::optional<StringRef> name = metricValue.getAsString();
          std::optional<unsigned> index =
              name ? coverageMetricIndex(*name) : std::nullopt;
          if (!name || !index || !seen.insert(*name).second) {
            module.emitError(
                "coverage rule metrics must contain unique line, toggle, "
                "functional, assertion, or fsm names");
            return failure();
          }
          rule.metrics.set(*index);
        }
      }

      auto parseString = [&](StringRef name,
                             std::optional<std::string> &result) {
        const llvm::json::Value *value = record->get(name);
        if (!value)
          return success();
        std::optional<StringRef> stringValue = value->getAsString();
        if (!stringValue) {
          module.emitError("coverage rule '") << name << "' must be a string";
          return failure();
        }
        result = stringValue->str();
        return success();
      };
      if (failed(parseString("file", rule.file)) ||
          failed(parseString("hierarchy", rule.hierarchy)))
        return failure();
      if (rule.file && StringRef(*rule.file).contains('\\')) {
        module.emitError("coverage file globs must use '/' separators");
        return failure();
      }
      if (rule.hierarchy && StringRef(*rule.hierarchy).contains('/')) {
        module.emitError("coverage hierarchy globs must use '.' separators");
        return failure();
      }
      if (const llvm::json::Value *reason = record->get("reason")) {
        std::optional<StringRef> value = reason->getAsString();
        if (!value) {
          module.emitError("coverage rule 'reason' must be a string");
          return failure();
        }
        if (group == "include") {
          module.emitError("coverage include rules cannot carry a reason");
          return failure();
        }
        rule.reason = value->str();
      }
      rules.push_back(std::move(rule));
    }
    return success();
  };

  if (failed(parseRules("include", configuration.includes)) ||
      failed(parseRules("exclude", configuration.excludes)))
    return failure();
  return configuration;
}

static std::optional<StringRef> findLineComment(StringRef line,
                                                bool &inBlockComment) {
  bool inString = false;
  bool escaped = false;
  for (size_t index = 0; index < line.size(); ++index) {
    const char current = line[index];
    const char next = index + 1 < line.size() ? line[index + 1] : '\0';
    if (inBlockComment) {
      if (current == '*' && next == '/') {
        inBlockComment = false;
        ++index;
      }
      continue;
    }
    if (inString) {
      if (escaped) {
        escaped = false;
      } else if (current == '\\') {
        escaped = true;
      } else if (current == '"') {
        inString = false;
      }
      continue;
    }
    if (current == '"') {
      inString = true;
      continue;
    }
    if (current == '/' && next == '*') {
      inBlockComment = true;
      ++index;
      continue;
    }
    if (current == '/' && next == '/')
      return line.drop_front(index + 2);
  }
  return std::nullopt;
}

static LogicalResult parseDirectiveMetrics(ModuleOp module, StringRef path,
                                           uint32_t line, StringRef text,
                                           llvm::SmallBitVector &metrics) {
  metrics = llvm::SmallBitVector(kCoverageMetricCount, true);
  if (text.empty())
    return success();
  metrics.reset();
  SmallVector<StringRef> names;
  text.split(names, ',', -1, false);
  llvm::SmallBitVector seen(kCoverageMetricCount);
  for (StringRef name : names) {
    name = name.trim();
    std::optional<unsigned> index = coverageMetricIndex(name);
    if (name.empty() || !index || seen.test(*index)) {
      module.emitError("malformed coverage directive at ")
          << path << ':' << line
          << ": metrics must be unique line, toggle, functional, assertion, "
             "or fsm names";
      return failure();
    }
    seen.set(*index);
    metrics.set(*index);
  }
  return success();
}

static LogicalResult parseCoverageDirectives(ModuleOp module, StringRef path,
                                             CoverageDirectiveFile &result) {
  auto buffer = llvm::MemoryBuffer::getFile(path, false, false);
  // Synthetic and protected source identities deliberately have no readable
  // backing file. Their obligations remain usable without source directives.
  if (!buffer)
    return success();

  std::array<SmallVector<ActiveDirective>, kCoverageMetricCount> active;
  bool inBlockComment = false;
  SmallVector<StringRef> lines;
  (*buffer)->getBuffer().split(lines, '\n');
  for (auto [lineIndex, sourceLine] : llvm::enumerate(lines)) {
    const uint32_t line = static_cast<uint32_t>(lineIndex + 1);
    std::optional<StringRef> comment =
        findLineComment(sourceLine, inBlockComment);
    if (!comment)
      continue;
    StringRef directive = comment->trim();
    constexpr StringLiteral marker = "talos coverage";
    if (!directive.starts_with(marker))
      continue;
    directive = directive.drop_front(marker.size());
    if (!directive.empty() && !llvm::isSpace(directive.front())) {
      module.emitError("malformed coverage directive at ")
          << path << ':' << line;
      return failure();
    }
    directive = directive.ltrim();
    size_t actionEnd = directive.find_first_of(" \t\r");
    StringRef action = actionEnd == StringRef::npos
                           ? directive
                           : directive.take_front(actionEnd);
    StringRef remainder = actionEnd == StringRef::npos
                              ? StringRef{}
                              : directive.drop_front(actionEnd).trim();
    const bool isOff = action == "off";
    const bool isOn = action == "on";
    if (!isOff && !isOn) {
      module.emitError("unknown coverage directive at ")
          << path << ':' << line << ": expected 'off' or 'on'";
      return failure();
    }

    std::string reason = "source directive";
    StringRef metricText = remainder;
    size_t whitespace = remainder.find_first_of(" \t\r");
    StringRef trailing;
    if (whitespace != StringRef::npos) {
      metricText = remainder.take_front(whitespace);
      trailing = remainder.drop_front(whitespace).trim();
    } else if (remainder.starts_with("reason=")) {
      metricText = {};
      trailing = remainder;
    }
    if (!trailing.empty()) {
      if (!isOff || !trailing.starts_with("reason=")) {
        module.emitError("malformed coverage directive at ")
            << path << ':' << line;
        return failure();
      }
      StringRef encodedReason = trailing.drop_front(sizeof("reason=") - 1);
      llvm::Expected<llvm::json::Value> parsedReason =
          llvm::json::parse(encodedReason);
      if (!parsedReason) {
        llvm::consumeError(parsedReason.takeError());
        module.emitError("malformed coverage directive reason at ")
            << path << ':' << line;
        return failure();
      }
      std::optional<StringRef> text = parsedReason->getAsString();
      if (!text) {
        module.emitError("coverage directive reason must be a string at ")
            << path << ':' << line;
        return failure();
      }
      reason = text->str();
    }

    llvm::SmallBitVector metrics;
    if (failed(parseDirectiveMetrics(module, path, line, metricText, metrics)))
      return failure();
    if (isOn) {
      for (int metric = metrics.find_first(); metric >= 0;
           metric = metrics.find_next(metric)) {
        if (active[metric].empty()) {
          module.emitError("unmatched coverage 'on' directive at ")
              << path << ':' << line;
          return failure();
        }
      }
      for (int metric = metrics.find_first(); metric >= 0;
           metric = metrics.find_next(metric)) {
        ActiveDirective opened = std::move(active[metric].back());
        active[metric].pop_back();
        if (opened.beginLine < line)
          result.intervals[metric].push_back(
              {opened.beginLine, line - 1, std::move(opened.reason)});
      }
      continue;
    }
    for (int metric = metrics.find_first(); metric >= 0;
         metric = metrics.find_next(metric))
      active[metric].push_back({line + 1, reason});
  }

  for (unsigned metric = 0; metric != active.size(); ++metric) {
    if (active[metric].empty())
      continue;
    const ActiveDirective &opened = active[metric].back();
    module.emitError("unbalanced coverage 'off' directive at ")
        << path << ':' << opened.beginLine - 1;
    return failure();
  }
  return success();
}

static std::optional<StringRef>
directiveReason(const CoverageDirectiveFile &file, unsigned metric,
                uint32_t beginLine, uint32_t endLine) {
  const DirectiveInterval *selected = nullptr;
  for (const DirectiveInterval &interval : file.intervals[metric]) {
    if (interval.endLine < beginLine || interval.beginLine > endLine)
      continue;
    if (!selected || interval.beginLine >= selected->beginLine)
      selected = &interval;
  }
  return selected ? std::optional<StringRef>(selected->reason) : std::nullopt;
}

static bool isMetricEnabled(ModuleOp module, StringRef expected) {
  auto metrics = cov::get<cov::Metrics>(module);
  if (!metrics)
    return false;
  return llvm::any_of(metrics, [&](Attribute metric) {
    auto text = dyn_cast<StringAttr>(metric);
    return text && text.getValue() == expected;
  });
}

static bool isLineMetricEnabled(ModuleOp module) {
  return isMetricEnabled(module, "line");
}

static coverage::Digest digestFile(StringRef path) {
  auto buffer = llvm::MemoryBuffer::getFile(path, false, false);
  if (!buffer)
    return {};
  StringRef contents = (*buffer)->getBuffer();
  return coverage::sha256(reinterpret_cast<const uint8_t *>(contents.data()),
                          contents.size());
}

} // namespace

uint64_t appendText(uint64_t hash, StringRef text) {
  hash = talos_stable_hash_append_uint_le(hash, text.size(), 8);
  return talos_stable_hash_append(hash, text.data(), text.size());
}

uint64_t stableID(StringRef kind, StringRef identity) {
  uint64_t hash = appendText(TALOS_STABLE_HASH_OFFSET_BASIS, kind);
  hash = appendText(hash, identity);
  return hash ? hash : 1;
}

std::string applyPrefixMaps(StringRef path, ArrayRef<PrefixMap> mappings) {
  std::string normalized = normalizeSeparators(path);
  for (const PrefixMap &mapping : mappings) {
    StringRef value(normalized);
    if (!value.starts_with(mapping.from))
      continue;
    std::string result = mapping.to;
    result.append(value.drop_front(mapping.from.size()));
    return normalizeSeparators(result);
  }
  return normalized;
}

bool matchesRule(const CoverageRule &rule, unsigned metric, StringRef file,
                 StringRef hierarchy) {
  if (!rule.metrics.test(metric))
    return false;
  if (rule.file && !matchCoverageGlob(*rule.file, file, '/'))
    return false;
  if (rule.hierarchy && !matchCoverageGlob(*rule.hierarchy, hierarchy, '.'))
    return false;
  return true;
}

std::optional<StringRef>
directiveReason(const llvm::StringMap<CoverageDirectiveFile> &files,
                unsigned metric, const SourceRange &range) {
  auto lookup = [&](StringRef path, uint32_t line) -> std::optional<StringRef> {
    auto found = files.find(normalizeSeparators(path));
    if (found == files.end())
      return std::nullopt;
    return directiveReason(found->second, metric, line, line);
  };
  return lookup(range.startFile, range.startLine);
}

std::optional<SourceRange> decodeSourceRange(Attribute attribute) {
  auto typeAttr = dyn_cast_or_null<TypeAttr>(attribute);
  auto range = typeAttr ? dyn_cast<ir::SourceRangeType>(typeAttr.getValue())
                        : ir::SourceRangeType{};
  if (range) {
    if (!range.getStartLine() || !range.getEndLine())
      return std::nullopt;
    return SourceRange{range.getStartFile().str(), range.getEndFile().str(),
                       range.getMacroName().str(), range.getStartLine(),
                       range.getStartColumn(),     range.getEndLine(),
                       range.getEndColumn()};
  }
  auto encoded = dyn_cast_or_null<DictionaryAttr>(attribute);
  if (!encoded)
    return std::nullopt;
  auto startFile = encoded.getAs<StringAttr>("start_file");
  auto endFile = encoded.getAs<StringAttr>("end_file");
  auto macroName = encoded.getAs<StringAttr>("macro_name");
  auto startLine = encoded.getAs<IntegerAttr>("start_line");
  auto startColumn = encoded.getAs<IntegerAttr>("start_column");
  auto endLine = encoded.getAs<IntegerAttr>("end_line");
  auto endColumn = encoded.getAs<IntegerAttr>("end_column");
  if (!startFile || !endFile || !macroName || !startLine || !startColumn ||
      !endLine || !endColumn || !startLine.getType().isSignlessInteger(32) ||
      !startColumn.getType().isSignlessInteger(32) ||
      !endLine.getType().isSignlessInteger(32) ||
      !endColumn.getType().isSignlessInteger(32) ||
      startLine.getValue().isNegative() ||
      startColumn.getValue().isNegative() || endLine.getValue().isNegative() ||
      endColumn.getValue().isNegative() || startLine.getValue().isZero() ||
      endLine.getValue().isZero())
    return std::nullopt;
  return SourceRange{
      startFile.getValue().str(),
      endFile.getValue().str(),
      macroName.getValue().str(),
      static_cast<uint32_t>(startLine.getValue().getZExtValue()),
      static_cast<uint32_t>(startColumn.getValue().getZExtValue()),
      static_cast<uint32_t>(endLine.getValue().getZExtValue()),
      static_cast<uint32_t>(endColumn.getValue().getZExtValue())};
}

std::optional<SourceInfo> getSourceInfo(Operation *operation) {
  std::optional<SourceRange> expanded =
      decodeSourceRange(operation->getAttr("source_range"));
  if (!expanded)
    return std::nullopt;
  SourceInfo result{std::move(*expanded), std::nullopt, {}};
  result.original =
      decodeSourceRange(operation->getAttr("original_source_range"));
  operation->walk<WalkOrder::PreOrder>([&](Operation *nested) -> WalkResult {
    // A nested executable statement owns a separate coverage point. Do not
    // make the parent's identity depend on the child's macro inventory.
    if (nested != operation && isExecutableStatement(nested))
      return WalkResult::skip();
    auto stack = nested->getAttrOfType<ArrayAttr>("macro_expansion_stack");
    if (!stack)
      return WalkResult::advance();
    uint64_t node = 0;
    if (auto attr = nested->getAttrOfType<IntegerAttr>("node_id"))
      node = attr.getValue().getZExtValue();
    result.macroFrames.reserve(result.macroFrames.size() + stack.size());
    for (Attribute attribute : stack) {
      auto frame = dyn_cast<DictionaryAttr>(attribute);
      if (!frame)
        continue;
      MacroFrame decoded;
      decoded.node = node;
      if (auto name = frame.getAs<StringAttr>("name"))
        decoded.name = name.getValue().str();
      decoded.definition = decodeSourceRange(frame.get("definition"));
      decoded.invocation = decodeSourceRange(frame.get("invocation"));
      result.macroFrames.push_back(std::move(decoded));
    }
    return WalkResult::advance();
  });
  return result;
}

uint64_t appendSourceRange(uint64_t hash, const SourceRange &range,
                           ArrayRef<PrefixMap> prefixMaps) {
  hash = appendText(hash, applyPrefixMaps(range.startFile, prefixMaps));
  hash = appendText(hash, applyPrefixMaps(range.endFile, prefixMaps));
  hash = talos_stable_hash_append_uint_le(hash, range.startLine, 4);
  hash = talos_stable_hash_append_uint_le(hash, range.startColumn, 4);
  hash = talos_stable_hash_append_uint_le(hash, range.endLine, 4);
  hash = talos_stable_hash_append_uint_le(hash, range.endColumn, 4);
  return appendText(hash, range.macroName);
}

uint64_t appendOptionalSourceRange(uint64_t hash,
                                   const std::optional<SourceRange> &range,
                                   ArrayRef<PrefixMap> prefixMaps) {
  hash = talos_stable_hash_append_uint_le(hash, range.has_value(), 1);
  return range ? appendSourceRange(hash, *range, prefixMaps) : hash;
}

std::optional<SourceRange> getSiteRange(Operation *operation) {
  if (std::optional<SourceRange> range =
          decodeSourceRange(operation->getAttr("source_range")))
    return range;
  auto location = operation->getLoc()->findInstanceOf<FileLineColLoc>();
  if (!location)
    return std::nullopt;
  return SourceRange{location.getFilename().str(),
                     location.getFilename().str(),
                     {},
                     location.getLine(),
                     location.getColumn(),
                     location.getLine(),
                     location.getColumn()};
}

bool isExecutableStatement(Operation *operation) {
  StringRef name = operation->getName().getStringRef();
  if (!name.starts_with("talos.sv.statement."))
    return false;
  // IEEE 1800-2017 16.14.4 defines restrict as a formal constraint that is
  // not verified in simulation, so it has no simulator execution obligation.
  if (auto assertion =
          dyn_cast<ir::SVConcurrentAssertionStatementOp>(operation);
      assertion &&
      assertion.getAssertionKind() == ir::SVAssertionKind::Restrict)
    return false;
  if (name == "talos.sv.statement.empty" ||
      name == "talos.sv.statement.block" || name == "talos.sv.statement.list")
    return false;
  // A declaration without an initializer has no procedural execution effect.
  if (name == "talos.sv.statement.variable_declaration") {
    Region &region = operation->getRegion(0);
    return !region.empty() && !region.front().empty();
  }
  return true;
}

LogicalResult CoveragePreparation::parseDirectiveFile(StringRef path) {
  std::string key = normalizeSeparators(path);
  auto [entry, inserted] = directiveFiles.try_emplace(key);
  if (!inserted)
    return success();
  return parseCoverageDirectives(module, path, entry->second);
}

LogicalResult
CoveragePreparation::parseDirectiveRange(const SourceRange &range) {
  if (failed(parseDirectiveFile(range.startFile)))
    return failure();
  if (normalizeSeparators(range.startFile) !=
      normalizeSeparators(range.endFile))
    return parseDirectiveFile(range.endFile);
  return success();
}

void CoveragePreparation::parseCoverageInputs() {
  bool invalidDirective = false;
  if (auto sourceFiles = cov::get<cov::SourceFiles>(module)) {
    for (Attribute attribute : sourceFiles) {
      auto path = dyn_cast<StringAttr>(attribute);
      if (!path || failed(parseDirectiveFile(path.getValue()))) {
        invalidDirective = true;
        break;
      }
    }
  }
  module.walk([&](Operation *operation) {
    if (invalidDirective)
      return;
    auto parseRangeAttribute = [&](StringRef name) {
      std::optional<SourceRange> range =
          decodeSourceRange(operation->getAttr(name));
      if (range && failed(parseDirectiveRange(*range)))
        invalidDirective = true;
    };
    parseRangeAttribute("source_range");
    parseRangeAttribute("original_source_range");
    if (auto path = operation->getAttrOfType<StringAttr>("source_file");
        path && failed(parseDirectiveFile(path.getValue())))
      invalidDirective = true;
    if (auto location = operation->getLoc()->findInstanceOf<FileLineColLoc>();
        location &&
        failed(parseDirectiveFile(location.getFilename().getValue())))
      invalidDirective = true;
    if (auto stack =
            operation->getAttrOfType<ArrayAttr>("macro_expansion_stack")) {
      for (Attribute attribute : stack) {
        auto frame = dyn_cast<DictionaryAttr>(attribute);
        if (!frame)
          continue;
        for (StringRef field : {"definition", "invocation"}) {
          std::optional<SourceRange> range =
              decodeSourceRange(frame.get(field));
          if (range && failed(parseDirectiveRange(*range)))
            invalidDirective = true;
        }
      }
    }
  });
  if (invalidDirective) {
    signalPassFailure();
    return;
  }

  coverageConfiguration = parseCoverageConfiguration(module);
  if (failed(coverageConfiguration)) {
    signalPassFailure();
    return;
  }

  if (auto maps = cov::get<cov::PrefixMaps>(module)) {
    for (Attribute attribute : maps) {
      auto value = dyn_cast<StringAttr>(attribute);
      if (!value)
        continue;
      auto [from, to] = value.getValue().split('=');
      prefixMaps.push_back(
          {normalizeSeparators(from), normalizeSeparators(to)});
    }
  }
}

FailureOr<uint64_t> CoveragePreparation::internFile(StringRef originalPath) {
  std::string storedPath = applyPrefixMaps(originalPath, prefixMaps);
  if (auto found = fileIDs.find(storedPath); found != fileIDs.end())
    return found->second;
  uint64_t id = stableID("source", storedPath);
  auto [foundPath, inserted] = filePaths.try_emplace(id, storedPath);
  if (!inserted && foundPath->second != storedPath) {
    module.emitError("coverage source-file ID hash collision between '")
        << foundPath->second << "' and '" << storedPath << "'";
    return failure();
  }
  fileIDs[storedPath] = id;
  schema.sourceFiles.push_back({id, storedPath, digestFile(originalPath)});
  return id;
}

void CoveragePreparation::inventoryScopes() {
  schema.producer = "talos prototype";
  llvm::DenseMap<uint64_t, Operation *> scopeOwners;
  for (sim::SimDesignOp design : module.getOps<sim::SimDesignOp>()) {
    ScopeInventory inventory;
    SmallVector<sim::SimScopeDeclOp> declarations(
        design.getBody().front().getOps<sim::SimScopeDeclOp>());
    sortCoverageRecords(declarations, [](auto entry) {
      return coverageOrderKey(entry.getId());
    });
    for (sim::SimScopeDeclOp declaration : declarations) {
      std::string name =
          declaration.getId() == 0
              ? std::string("$root")
              : declaration.getHierarchicalName().value_or(StringRef{}).str();
      if (name.empty())
        name = ("scope." + Twine(declaration.getId())).str();
      std::string identity = design.getSymName().str();
      identity.push_back('\0');
      identity.append(name);
      uint64_t id = stableID("scope", identity);
      auto [owner, inserted] = scopeOwners.try_emplace(id, declaration);
      if (!inserted) {
        declaration.emitError("coverage scope ID hash collision")
            << " with " << owner->second->getLoc();
        signalPassFailure();
        return;
      }
      uint64_t parent = 0;
      if (std::optional<uint64_t> sourceParent = declaration.getParent()) {
        auto found = inventory.ids.find(*sourceParent);
        if (found == inventory.ids.end()) {
          declaration.emitError(
              "coverage scope parent has not been inventoried");
          signalPassFailure();
          return;
        }
        parent = found->second;
      }
      uint32_t kind = declaration.getVpiKind().value_or(uint32_t(0));
      inventory.ids[declaration.getId()] = id;
      inventory.hierarchies.try_emplace(id, name);
      inventory.kinds.try_emplace(id, kind);
      declaration.setCoverageId(id);
      schema.scopes.push_back(
          {id, parent, name, kind,
           declaration.getDefinitionName().value_or(StringRef{}).str()});
    }
    scopeInventories.try_emplace(design.getOperation(), std::move(inventory));
  }
}

void CoveragePreparation::serializeSchema() {
  sortCoverageRecords(schema.sourceFiles, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.scopes, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.exclusions, [](const auto &entry) {
    return coverageOrderKey(entry.metric, entry.entity);
  });

  module.walk(
      [](Operation *operation) { cov::remove<cov::SourceType>(operation); });

  std::vector<uint8_t> encoded;
  coverage::Diagnostic diagnostic;
  coverage::Status status = coverage::serialize(schema, encoded, &diagnostic);
  if (status != coverage::Status::Ok) {
    module.emitError() << "failed to serialize coverage schema: "
                       << coverage::statusName(status)
                       << (diagnostic.field ? " at field " : "")
                       << (diagnostic.field ? diagnostic.field : "")
                       << (diagnostic.detail.empty() ? "" : ": ")
                       << diagnostic.detail;
    signalPassFailure();
    return;
  }

  runtime::set<runtime::CoverageSchemaBlob>(
      module,
      DenseI8ArrayAttr::get(
          &getContext(),
          ArrayRef<int8_t>(reinterpret_cast<const int8_t *>(encoded.data()),
                           encoded.size())));
}

void CoveragePreparation::run() {
  simlowering::SemanticTypeIndex semanticTypes(module);
  simlowering::ScopedSemanticTypeIndex semanticTypeScope(semanticTypes);
  bool hasExecutableCovergroups = false;
  module.walk(
      [&](sim::SimCovergroupDeclOp) { hasExecutableCovergroups = true; });
  bool hasCoverageSystemCall = false;
  module.walk([&](ir::SVCallExpressionOp call) {
    if (hasCoverageSystemCall || !call.getIsSystemCall())
      return;
    hasCoverageSystemCall =
        llvm::StringSwitch<bool>(call.getCalleeName())
            .Cases({"$coverage_control", "$coverage_get_max", "$coverage_get",
                    "$coverage_merge", "$coverage_save",
                    "$set_coverage_db_name", "$load_coverage_db",
                    "$get_coverage"},
                   true)
            .Default(false);
  });
  // A system call needs the exact schema even when no metric was selected:
  // Clause 40 queries must return SV_COV_NOCOV rather than fail the runtime
  // lifecycle, instance arguments still need stable scope identities, and
  // functional database calls request persistence of otherwise-unused types.
  if (!cov::has<cov::Metrics>(module) && !hasExecutableCovergroups &&
      !hasCoverageSystemCall)
    return;

  parseCoverageInputs();
  if (hasFailed())
    return;

  inventoryScopes();
  if (hasFailed())
    return;

  if (isLineMetricEnabled(module)) {
    prepareLineCoverage();
    if (hasFailed())
      return;
  }

  // IEEE 1800-2023 40.2.2: assertion coverage records, for each elaborated
  // assert, assume, cover, and expect statement, whether it has succeeded.
  if (isMetricEnabled(module, "assertion")) {
    prepareAssertionCoverage();
    if (hasFailed())
      return;
  }

  // IEEE 1800-2023 40.2.2 and 40.4: FSM state coverage of the FSMs that
  // pragmas identify; automatic extraction is not required.
  if (isMetricEnabled(module, "fsm")) {
    prepareFsmCoverage();
    if (hasFailed())
      return;
  }

  if (isMetricEnabled(module, "toggle")) {
    prepareToggleCoverage();
    if (hasFailed())
      return;
  }

  // Source-level functional coverage remains operational without a reporting
  // flag. Its typed execution plan is therefore required whenever an
  // executable covergroup declaration survives preparation; the metric flag
  // additionally controls persistence/unused-schema retention elsewhere.
  if (isMetricEnabled(module, "functional") || hasExecutableCovergroups) {
    prepareFunctionalCoverage();
    if (hasFailed())
      return;
  }

  serializeSchema();
}

void TalosSimPrepareCoveragePass::runOnOperation() {
  CoveragePreparation preparation(getOperation());
  preparation.run();
  if (preparation.hasFailed())
    signalPassFailure();
}

} // namespace talos
