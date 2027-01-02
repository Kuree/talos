//===- driver.cpp - Talos compiler driver -------------------------------===//
//
// This executable owns compilation policy: source files, command files,
// include paths, macros, libraries, language revision, and the selected output
// action.
//
//===----------------------------------------------------------------------===//

#include "NativeInputs.h"
#include "talos/Conversion/SimulationToSchedule.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#if TALOS_HAS_HOST_C_RUNTIME
#include "HostCRuntime.h"
#endif
#include "DriverMain.h"
#include "Options.h"
#include "PassFailure.h"
#include "PassIRDump.h"
#include "TargetBackend.h"

#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/Coverage/CoverageDialect.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/SAIF/SAIFDialect.h"
#include "talos/Dialect/Schedule/Export.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosDialect.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "talos/Dialect/Talos/Transforms/Passes.h"
#include "talos/Dialect/UPF/UPFDialect.h"
#include "talos/Frontend/Frontend.h"
#include "talos/Frontend/SAIF.h"
#include "talos/Frontend/UPF.h"
#include "talos/Support/ContextCache.h"
#include "talos/Version.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/AsmState.h"
#include "mlir/IR/DialectRegistry.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Pass/PassManager.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Option/Arg.h"
#include "llvm/Option/ArgList.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/ThreadPool.h"
#include "llvm/Support/Threading.h"
#include "llvm/Support/ToolOutputFile.h"
#include "llvm/Support/WithColor.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Triple.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
/// Destination of --fallback-report. Opened once, so a generic-scheduler
/// retry appends to the same file, and it lives until exit because native
/// lowering after the main pipeline still reports into it. Destruction
/// detaches it first.
struct FallbackReportFile {
  std::unique_ptr<llvm::raw_fd_ostream> stream;
  ~FallbackReportFile() { talos::native::setFallbackReportStream(nullptr); }
} fallbackReport;
} // namespace

using namespace llvm;
using namespace llvm::opt;
using namespace mlir;
using namespace talos::driver::options;

namespace {

static std::string driverExecutablePath;

static void emitDriverError(const Twine &message) {
  WithColor::error(errs(), "talos") << message << '\n';
}

static bool validateCoverageConfiguration(StringRef path,
                                          std::string &contents) {
  auto buffer = MemoryBuffer::getFile(path);
  if (!buffer) {
    emitDriverError(Twine("cannot read coverage configuration '") + path +
                    "': " + buffer.getError().message());
    return false;
  }
  contents = (*buffer)->getBuffer().str();
  Expected<json::Value> parsed = json::parse(contents);
  if (!parsed) {
    emitDriverError(Twine("invalid coverage configuration '") + path +
                    "': " + toString(parsed.takeError()));
    return false;
  }
  json::Object *root = parsed->getAsObject();
  if (!root) {
    emitDriverError("coverage configuration root must be an object");
    return false;
  }
  for (const auto &field : *root)
    if (field.first != "include" && field.first != "exclude") {
      emitDriverError(Twine("unknown coverage configuration field '") +
                      field.first.str() + "'");
      return false;
    }
  for (StringRef group : {"include", "exclude"}) {
    const json::Value *records = root->get(group);
    if (!records)
      continue;
    const json::Array *array = records->getAsArray();
    if (!array) {
      emitDriverError(Twine("coverage '") + group + "' must be an array");
      return false;
    }
    for (const json::Value &entry : *array) {
      const json::Object *record = entry.getAsObject();
      if (!record) {
        emitDriverError(Twine("coverage '") + group +
                        "' entries must be objects");
        return false;
      }
      for (const auto &field : *record)
        if (field.first != "metrics" && field.first != "file" &&
            field.first != "hierarchy" && field.first != "reason") {
          emitDriverError(Twine("unknown coverage rule field '") +
                          field.first.str() + "'");
          return false;
        }
      if (const json::Value *metrics = record->get("metrics")) {
        const json::Array *list = metrics->getAsArray();
        if (!list || list->empty()) {
          emitDriverError("coverage rule metrics must be a nonempty array");
          return false;
        }
        llvm::StringSet<> seen;
        for (const json::Value &metricValue : *list) {
          std::optional<StringRef> metric = metricValue.getAsString();
          if (!metric ||
              (*metric != "line" && *metric != "toggle" &&
               *metric != "functional" && *metric != "assertion" &&
               *metric != "fsm") ||
              !seen.insert(*metric).second) {
            emitDriverError(
                "coverage rule metrics must contain unique line, toggle, "
                "functional, assertion, or fsm names");
            return false;
          }
        }
      }
      for (StringRef selector : {"file", "hierarchy", "reason"})
        if (const json::Value *value = record->get(selector))
          if (!value->getAsString()) {
            emitDriverError(Twine("coverage rule '") + selector +
                            "' must be a string");
            return false;
          }
      if (group == "include" && record->get("reason")) {
        emitDriverError("coverage include rules cannot carry a reason");
        return false;
      }
      if (auto file = record->getString("file"); file && file->contains('\\')) {
        emitDriverError("coverage file globs must use '/' separators");
        return false;
      }
      if (auto hierarchy = record->getString("hierarchy");
          hierarchy && hierarchy->contains('/')) {
        emitDriverError("coverage hierarchy globs must use '.' separators");
        return false;
      }
    }
  }
  return true;
}

static std::string resolveSVLibraryPath(StringRef root, StringRef path,
                                        bool appendExtension) {
  SmallString<256> resolved;
  if (!sys::path::is_absolute(path) && !root.empty()) {
    resolved = root;
    sys::path::append(resolved, path);
  } else {
    resolved = path;
  }
  if (appendExtension) {
    // Annex J names libraries without a suffix; the registered native target
    // supplies its shared-library extension.
    Triple target(TALOS_NATIVE_TARGET_TRIPLE);
    resolved += target.isOSWindows()  ? ".dll"
                : target.isOSDarwin() ? ".dylib"
                                      : ".so";
  }
  sys::path::remove_dots(resolved, true);
  return resolved.str().str();
}

static bool collectSVLibraryInputs(const InputArgList &args,
                                   SmallVectorImpl<std::string> &libraries) {
  SmallVector<std::string> bootstrapLibraries;
  SmallVector<std::string> directLibraries;
  std::string root;
  for (const Arg *arg : args) {
    if (arg->getOption().matches(OPT_sv_root)) {
      root = arg->getValue();
      continue;
    }
    if (arg->getOption().matches(OPT_sv_lib)) {
      directLibraries.push_back(
          resolveSVLibraryPath(root, arg->getValue(), true));
      continue;
    }
    if (!arg->getOption().matches(OPT_sv_liblist))
      continue;

    std::string bootstrapPath =
        resolveSVLibraryPath(root, arg->getValue(), false);
    ErrorOr<std::unique_ptr<MemoryBuffer>> buffer =
        MemoryBuffer::getFile(bootstrapPath, /*IsText=*/true);
    if (!buffer) {
      emitDriverError(Twine("could not read DPI bootstrap file '") +
                      bootstrapPath + "': " + buffer.getError().message());
      return false;
    }
    SmallVector<StringRef> lines;
    (*buffer)->getBuffer().split(lines, '\n');
    if (lines.empty() || lines.front().rtrim("\r") != "#!SV_LIBRARIES") {
      emitDriverError(Twine("DPI bootstrap file '") + bootstrapPath +
                      "' must begin with #!SV_LIBRARIES");
      return false;
    }
    for (auto [lineNumber, original] :
         llvm::enumerate(ArrayRef<StringRef>(lines).drop_front())) {
      StringRef line = original.rtrim("\r");
      StringRef trimmed = line.trim();
      if (trimmed.empty() || trimmed.starts_with("#"))
        continue;
      if (line.empty() || (line.front() != ' ' && line.front() != '\t')) {
        emitDriverError(Twine("DPI bootstrap file '") + bootstrapPath +
                        "' line " + Twine(lineNumber + 2) +
                        " must indent its library path");
        return false;
      }
      bootstrapLibraries.push_back(resolveSVLibraryPath(root, trimmed, true));
    }
  }
  llvm::StringSet<> seen;
  auto appendUnique = [&](ArrayRef<std::string> candidates) {
    for (const std::string &candidate : candidates)
      if (seen.insert(candidate).second)
        libraries.push_back(candidate);
  };
  // Annex J gives bootstrap entries precedence over direct -sv_lib entries,
  // independent of where their options occur on the command line.
  appendUnique(bootstrapLibraries);
  appendUnique(directLibraries);
  return true;
}

// Command files are the delivery format for real testbenches, and every other
// tool treats them as "my whole command line, in a file" rather than a
// frontend-only filelist. Expanding them into the driver's own argv before
// option parsing is what makes that true here: a `.f` may carry any talos
// option, not just the ones slang happens to understand. The frontend still
// receives everything, because buildSlangArguments() reconstructs slang's
// command line from the parsed options rather than forwarding the file.
//
// Tokenization mirrors slang's own command-file lexer (`#`, `//` and `/*`
// comments, `$VAR` expansion, backslash escapes, single and double quotes) so
// that a file accepted before is tokenized identically now.
static void tokenizeCommandFile(StringRef text, StringSaver &saver,
                                SmallVectorImpl<const char *> &tokens) {
  std::string current;
  bool pending = false;
  auto finish = [&]() {
    if (pending) {
      tokens.push_back(saver.save(StringRef(current)).data());
      current.clear();
      pending = false;
    }
  };

  const char *ptr = text.begin();
  const char *end = text.end();
  while (ptr != end) {
    char c = *ptr++;
    if (isSpace(static_cast<unsigned char>(c)) || c == '\0') {
      finish();
      continue;
    }

    // A '#' always starts a comment; '/' only when not already mid-argument,
    // so that path components like `a//b` survive.
    if (c == '#') {
      finish();
      while (ptr != end && *ptr != '\n' && *ptr != '\r')
        ++ptr;
      continue;
    }
    if (c == '/' && !pending && ptr != end) {
      if (*ptr == '/') {
        ++ptr;
        while (ptr != end && *ptr != '\n' && *ptr != '\r')
          ++ptr;
        continue;
      }
      if (*ptr == '*') {
        ++ptr;
        while (ptr != end) {
          char inner = *ptr++;
          if (inner == '*' && ptr != end && *ptr == '/') {
            ++ptr;
            break;
          }
        }
        continue;
      }
    }

    if (c == '$' && ptr != end) {
      // ${NAME} and $NAME both expand; an unset variable expands to nothing,
      // matching slang.
      const char *nameStart = ptr;
      bool braced = *ptr == '{';
      if (braced)
        ++nameStart;
      const char *scan = nameStart;
      while (scan != end &&
             (isAlnum(static_cast<unsigned char>(*scan)) || *scan == '_'))
        ++scan;
      if (scan != nameStart && (!braced || (scan != end && *scan == '}'))) {
        StringRef name(nameStart, scan - nameStart);
        ptr = braced ? scan + 1 : scan;
        if (std::optional<std::string> value = sys::Process::GetEnv(name)) {
          current.append(*value);
          pending = true;
        }
        continue;
      }
    }

    if (c == '\\') {
      if (ptr != end && *ptr != '\n' && *ptr != '\r') {
        current.push_back(*ptr++);
        pending = true;
      }
      continue;
    }

    // Any non-whitespace character starts an argument, so that a quoted empty
    // string still produces a token.
    pending = true;

    if (c == '\'') {
      while (ptr != end && *ptr != '\'')
        current.push_back(*ptr++);
      if (ptr != end)
        ++ptr;
      continue;
    }
    if (c == '"') {
      while (ptr != end && *ptr != '"') {
        char inner = *ptr++;
        if (inner == '\\' && ptr != end)
          inner = *ptr++;
        current.push_back(inner);
      }
      if (ptr != end)
        ++ptr;
      continue;
    }
    current.push_back(c);
  }
  finish();
}

/// Splices the contents of every `-f`/`--filelist` command file into `argv`,
/// recursively. Returns false after reporting a read error or a cycle.
///
/// This runs before option parsing, so it matches `-f` lexically rather than
/// semantically: a literal `-f` supplied as some other option's separate value
/// (`-D -f`) would be taken as a command file. Response-file expansion has the
/// same ambiguity everywhere it exists, and the alternative is parsing twice.
static bool expandCommandFiles(SmallVectorImpl<const char *> &argv,
                               StringSaver &saver,
                               SmallVectorImpl<std::string> &activeFiles) {
  // A testbench that includes a shared `.f` twice is legitimate; only a file
  // that (transitively) includes itself is an error, so track the active
  // chain rather than every file ever visited.
  static constexpr unsigned kMaxDepth = 64;
  if (activeFiles.size() > kMaxDepth) {
    emitDriverError("command files nested more than " + Twine(kMaxDepth) +
                    " levels deep");
    return false;
  }

  SmallVector<const char *> expanded;
  for (size_t index = 0, size = argv.size(); index != size; ++index) {
    StringRef argument(argv[index]);
    if (argument != "-f" && argument != "--filelist") {
      expanded.push_back(argv[index]);
      continue;
    }
    if (index + 1 == size) {
      emitDriverError("missing argument to '" + argument +
                      "' (expected a command file)");
      return false;
    }
    StringRef path(argv[++index]);

    SmallString<256> canonical(path);
    if (std::error_code error = sys::fs::real_path(path, canonical))
      canonical = path;
    if (llvm::is_contained(activeFiles, StringRef(canonical))) {
      emitDriverError("command file '" + path + "' includes itself");
      return false;
    }

    ErrorOr<std::unique_ptr<MemoryBuffer>> buffer =
        MemoryBuffer::getFile(path, /*IsText=*/true);
    if (!buffer) {
      emitDriverError("could not read command file '" + path +
                      "': " + buffer.getError().message());
      return false;
    }

    SmallVector<const char *> nested;
    tokenizeCommandFile((*buffer)->getBuffer(), saver, nested);
    activeFiles.emplace_back(canonical);
    bool expandedNested = expandCommandFiles(nested, saver, activeFiles);
    activeFiles.pop_back();
    if (!expandedNested)
      return false;
    expanded.append(nested.begin(), nested.end());
  }

  argv.assign(expanded.begin(), expanded.end());
  return true;
}

// The compute graph is deliberately operation-independent, but the schedule
// inspector can still relate a fragment to the source location retained by
// its control-flow boundary or owning code unit. Keep this provenance next to
// the diagnostic instead of adding it to the versioned runtime graph schema.
static FileLineColLoc
scheduleSourceLocation(SymbolTable &symbols,
                       talos::schedule::ComputeFragmentAttr fragment) {
  auto function =
      symbols.lookup<talos::sim::SimFuncOp>(fragment.getFunction().getValue());
  if (!function)
    return {};
  Block *block =
      talos::analysis::lookupComputeGraphBlock(function, fragment.getBlock());
  Location source =
      block ? block->getTerminator()->getLoc() : function.getLoc();
  auto location = source->findInstanceOf<FileLineColLoc>();
  if (!location)
    location = function.getLoc()->findInstanceOf<FileLineColLoc>();
  if (!location)
    return {};
  return location;
}

static void
printScheduleSourceLocations(talos::sim::SimDesignOp design,
                             talos::schedule::ComputeGraphAttr graph,
                             raw_ostream &output) {
  SymbolTable symbols(design);
  bool first = true;
  output << " source_locations = [";
  for (Attribute node : graph.getNodes()) {
    auto fragment = dyn_cast<talos::schedule::ComputeFragmentAttr>(node);
    if (!fragment)
      continue;
    auto location = scheduleSourceLocation(symbols, fragment);
    if (!location)
      continue;
    if (!first)
      output << ", ";
    first = false;
    output << '#' << fragment.getId() << " = ";
    location.getFilename().print(output);
    output << ':' << location.getLine() << ':' << location.getColumn();
  }
  output << ']';
}

static bool parseUnsignedOption(const ArgList &args, OptSpecifier option,
                                StringRef spelling,
                                std::optional<uint32_t> &result) {
  const Arg *arg = args.getLastArg(option);
  if (!arg)
    return true;
  uint32_t value;
  if (StringRef(arg->getValue()).getAsInteger(10, value)) {
    emitDriverError(Twine("invalid value '") + arg->getValue() + "' for " +
                    spelling);
    return false;
  }
  result = value;
  return true;
}

struct DPIHeaderType {
  std::string spelling;
  std::string suffix;
  bool vector = false;
  bool openArray = false;
  bool aggregate = false;
};

class DPIHeaderTypes {
public:
  void reserveIdentifier(StringRef identifier) {
    reservedIdentifiers.insert(identifier);
  }

  FailureOr<DPIHeaderType> get(mlir::Type type, Location location,
                               bool legacy = false) {
    FailureOr<talos::DPIABIType> abi =
        talos::classifyDPIABIType(type, location);
    if (failed(abi))
      return failure();
    if (abi->kind != talos::DPIABIKind::UnpackedAggregate) {
      std::string suffix;
      if (abi->isVector())
        suffix = ("[" + Twine((uint64_t{abi->width} + 31) / 32) + "]").str();
      StringRef spelling = talos::getDPICTypeSpelling(*abi);
      if (legacy && abi->isVector())
        spelling = abi->kind == talos::DPIABIKind::BitVector
                       ? "svBitPackedArrRef"
                       : "svLogicPackedArrRef";
      return DPIHeaderType{spelling.str(), suffix, abi->isVector(),
                           abi->kind == talos::DPIABIKind::OpenArray, false};
    }
    SmallVector<uint64_t> dimensions;
    while (true) {
      if (auto array = dyn_cast<talos::ir::RangedUnpackedArrayType>(type)) {
        uint64_t left = static_cast<uint64_t>(array.getLeft());
        uint64_t right = static_cast<uint64_t>(array.getRight());
        uint64_t distance =
            array.getLeft() >= array.getRight() ? left - right : right - left;
        if (distance == UINT64_MAX) {
          emitError(location) << "DPI array extent is not representable";
          return failure();
        }
        dimensions.push_back(distance + 1);
        type = array.getElementType();
        continue;
      }
      if (auto array = dyn_cast<talos::ir::UnpackedArrayType>(type)) {
        dimensions.push_back(array.getSize());
        type = array.getElementType();
        continue;
      }
      break;
    }
    if (!dimensions.empty()) {
      FailureOr<DPIHeaderType> element = get(type, location);
      if (failed(element) || element->openArray)
        return failure();
      std::string suffix;
      for (uint64_t dimension : dimensions)
        suffix += ("[" + Twine(dimension) + "]").str();
      suffix += element->suffix;
      return DPIHeaderType{element->spelling, suffix, false, false, true};
    }

    auto aggregate = dyn_cast<talos::ir::SourceAggregateType>(type);
    if (!aggregate || aggregate.getIsPacked() || aggregate.getIsUnion()) {
      emitError(location)
          << "DPI header generation requires a named unpacked struct";
      return failure();
    }
    auto found = names.find(type);
    if (found != names.end())
      return DPIHeaderType{found->second, {}, false, false, true};
    std::string name = sanitize(aggregate.getName().getValue());
    if (name.empty())
      name = ("talos_dpi_struct_" + Twine(names.size())).str();
    std::string baseName = name;
    for (uint64_t suffix = 1;; ++suffix) {
      auto collision = namedTypes.find(name);
      if ((collision == namedTypes.end() || collision->second == type) &&
          !reservedIdentifiers.contains(name))
        break;
      name = (baseName + "_" + Twine(suffix)).str();
    }
    names.try_emplace(type, name);
    namedTypes.try_emplace(name, type);
    std::string definition = "typedef struct " + name + " {\n";
    llvm::StringSet<> fieldNames;
    for (auto [fieldIndex, attribute] :
         llvm::enumerate(aggregate.getFields())) {
      auto field = dyn_cast<DictionaryAttr>(attribute);
      auto fieldType = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
      auto fieldName = field ? field.getAs<StringAttr>("name") : StringAttr{};
      if (!fieldType || !fieldName) {
        emitError(location) << "DPI struct has incomplete field metadata";
        return failure();
      }
      FailureOr<DPIHeaderType> cField = get(fieldType.getValue(), location);
      if (failed(cField) || cField->openArray) {
        emitError(location) << "DPI struct field has no concrete C type";
        return failure();
      }
      std::string cName = sanitize(fieldName.getValue());
      if (cName.empty())
        cName = ("talos_field_" + Twine(fieldIndex)).str();
      std::string base = cName;
      for (uint64_t suffix = 1; !fieldNames.insert(cName).second; ++suffix)
        cName = (base + "_" + Twine(suffix)).str();
      definition +=
          "  " + cField->spelling + " " + cName + cField->suffix + ";\n";
    }
    definition += "} " + name + ";";
    definitions.push_back(std::move(definition));
    return DPIHeaderType{name, {}, false, false, true};
  }

  ArrayRef<std::string> getDefinitions() const { return definitions; }

private:
  static std::string sanitize(StringRef value) {
    std::string result;
    for (char character : value) {
      bool valid = llvm::isAlnum(static_cast<unsigned char>(character)) ||
                   character == '_';
      result += valid ? character : '_';
    }
    if (!result.empty() && llvm::isDigit(result.front()))
      result.insert(result.begin(), '_');
    static constexpr StringLiteral keywords[] = {"alignas",
                                                 "alignof",
                                                 "and",
                                                 "and_eq",
                                                 "asm",
                                                 "atomic_cancel",
                                                 "atomic_commit",
                                                 "atomic_noexcept",
                                                 "auto",
                                                 "bitand",
                                                 "bitor",
                                                 "bool",
                                                 "break",
                                                 "case",
                                                 "catch",
                                                 "char",
                                                 "char8_t",
                                                 "char16_t",
                                                 "char32_t",
                                                 "class",
                                                 "co_await",
                                                 "co_return",
                                                 "co_yield",
                                                 "compl",
                                                 "concept",
                                                 "const",
                                                 "consteval",
                                                 "constexpr",
                                                 "constinit",
                                                 "const_cast",
                                                 "continue",
                                                 "contract_assert",
                                                 "decltype",
                                                 "default",
                                                 "delete",
                                                 "do",
                                                 "double",
                                                 "dynamic_cast",
                                                 "else",
                                                 "enum",
                                                 "explicit",
                                                 "export",
                                                 "extern",
                                                 "false",
                                                 "float",
                                                 "for",
                                                 "friend",
                                                 "goto",
                                                 "if",
                                                 "import",
                                                 "inline",
                                                 "int",
                                                 "long",
                                                 "module",
                                                 "mutable",
                                                 "namespace",
                                                 "new",
                                                 "noexcept",
                                                 "not",
                                                 "not_eq",
                                                 "nullptr",
                                                 "operator",
                                                 "or",
                                                 "or_eq",
                                                 "private",
                                                 "protected",
                                                 "public",
                                                 "reflexpr",
                                                 "register",
                                                 "reinterpret_cast",
                                                 "requires",
                                                 "restrict",
                                                 "return",
                                                 "short",
                                                 "signed",
                                                 "sizeof",
                                                 "static",
                                                 "static_assert",
                                                 "static_cast",
                                                 "struct",
                                                 "switch",
                                                 "synchronized",
                                                 "template",
                                                 "this",
                                                 "thread_local",
                                                 "throw",
                                                 "true",
                                                 "try",
                                                 "typedef",
                                                 "typeid",
                                                 "typename",
                                                 "typeof",
                                                 "typeof_unqual",
                                                 "union",
                                                 "unsigned",
                                                 "using",
                                                 "virtual",
                                                 "void",
                                                 "volatile",
                                                 "wchar_t",
                                                 "while",
                                                 "xor",
                                                 "xor_eq",
                                                 "_Alignas",
                                                 "_Alignof",
                                                 "_Atomic",
                                                 "_BitInt",
                                                 "_Bool",
                                                 "_Complex",
                                                 "_Decimal128",
                                                 "_Decimal32",
                                                 "_Decimal64",
                                                 "_Generic",
                                                 "_Imaginary",
                                                 "_Noreturn",
                                                 "_Static_assert",
                                                 "_Thread_local"};
    if (llvm::is_contained(keywords, result))
      result.insert(0, "talos_");
    return result;
  }

  llvm::DenseMap<mlir::Type, std::string> names;
  StringMap<mlir::Type> namedTypes;
  llvm::StringSet<> reservedIdentifiers;
  SmallVector<std::string> definitions;
};

static LogicalResult writeDPIHeader(ModuleOp module, raw_ostream &output) {
  llvm::StringMap<std::string> prototypes;
  DPIHeaderTypes headerTypes;
  module.walk([&](talos::ir::SVSubroutineSymbolOp op) {
    bool imported = op.getIsDpiImport().value_or(false);
    StringAttr identifier = imported ? op.getDpiCIdentifierAttr()
                                     : op.getDpiExportCIdentifierAttr();
    if (identifier)
      headerTypes.reserveIdentifier(identifier.getValue());
  });
  WalkResult walked = module.walk([&](talos::ir::SVSubroutineSymbolOp op) {
    bool imported = op.getIsDpiImport().value_or(false);
    StringAttr exported = op.getDpiExportCIdentifierAttr();
    if (!imported && !exported)
      return WalkResult::advance();
    StringAttr cIdentifier = imported ? op.getDpiCIdentifierAttr() : exported;
    if (!cIdentifier) {
      op.emitError("DPI subroutine has no resolved C identifier");
      return WalkResult::interrupt();
    }
    bool legacy = op.getDpiLegacy().value_or(false);
    SmallVector<std::string> arguments;
    unsigned argumentIndex = 0;
    for (Operation &child : op.getRegion().front()) {
      auto formal = dyn_cast<talos::ir::SVFormalArgumentSymbolOp>(child);
      if (!formal)
        continue;
      std::optional<mlir::Type> semanticType = formal.getSemanticType();
      if (!semanticType) {
        formal.emitError("DPI formal has no semantic type");
        return WalkResult::interrupt();
      }
      FailureOr<DPIHeaderType> type =
          headerTypes.get(*semanticType, formal.getLoc(), legacy);
      if (failed(type))
        return WalkResult::interrupt();
      auto direction = formal.getDirection();
      bool input = direction == talos::ir::SVArgumentDirection::In;
      bool pointer = !type->openArray && !type->aggregate &&
                     !(legacy && type->vector) && (!input || type->vector);
      std::string declaration;
      if (((input && (type->vector || type->aggregate)) || type->openArray) &&
          !StringRef(type->spelling).starts_with("const "))
        declaration += "const ";
      declaration += type->spelling;
      if (type->aggregate && type->suffix.empty())
        pointer = true;
      declaration += pointer ? " *" : " ";
      declaration += ("arg" + Twine(argumentIndex++)).str();
      if (type->aggregate)
        declaration += type->suffix;
      arguments.push_back(std::move(declaration));
    }

    bool task = op.getSubroutineKind() == talos::ir::SVSubroutineKind::Task;
    std::string returnType = task ? "int" : "";
    if (!task) {
      auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
      auto subroutine =
          semanticType
              ? dyn_cast<talos::ir::SubroutineType>(semanticType.getValue())
              : talos::ir::SubroutineType{};
      auto signature = subroutine
                           ? dyn_cast<FunctionType>(subroutine.getSignature())
                           : FunctionType{};
      if (!signature || signature.getNumResults() != 1) {
        op.emitError("DPI function has no resolved result signature");
        return WalkResult::interrupt();
      }
      if (isa<talos::ir::VoidType>(signature.getResult(0))) {
        returnType = "void";
      } else {
        FailureOr<DPIHeaderType> result =
            headerTypes.get(signature.getResult(0), op.getLoc());
        if (failed(result))
          return WalkResult::interrupt();
        if (result->vector) {
          returnType = "void";
          arguments.insert(arguments.begin(), result->spelling + " *result");
        } else {
          returnType = result->spelling;
        }
      }
    }
    std::string prototype =
        returnType + " " + cIdentifier.getValue().str() + "(";
    if (arguments.empty()) {
      prototype += "void";
    } else {
      for (auto [index, argument] : llvm::enumerate(arguments)) {
        if (index)
          prototype += ", ";
        prototype += argument;
      }
    }
    prototype += ");";
    auto inserted = prototypes.try_emplace(cIdentifier.getValue(), prototype);
    if (!inserted.second && inserted.first->second != prototype) {
      op.emitError() << "C identifier '" << cIdentifier.getValue()
                     << "' has incompatible DPI import/export signatures";
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  if (walked.wasInterrupted())
    return failure();
  output << "#ifndef TALOS_GENERATED_DPI_H\n"
            "#define TALOS_GENERATED_DPI_H\n\n"
            "#include <stdint.h>\n"
            "#include <svdpi.h>\n\n";
  for (const std::string &definition : headerTypes.getDefinitions())
    output << definition << "\n\n";
  output << "#ifdef __cplusplus\n"
            "extern \"C\" {\n"
            "#endif\n\n";
  SmallVector<StringRef> names;
  names.reserve(prototypes.size());
  for (auto &entry : prototypes)
    names.push_back(entry.getKey());
  llvm::sort(names);
  for (StringRef name : names)
    output << prototypes.lookup(name) << '\n';
  output << "\n#ifdef __cplusplus\n"
            "}\n"
            "#endif\n\n"
            "#endif\n";
  return success();
}

static void writeBindingReport(ModuleOp module, raw_ostream &output) {
  SmallVector<Operation *> instances;
  module.walk([&](Operation *instance) {
    if (!isa<talos::ir::SVInstanceSymbolOp,
             talos::ir::SVCheckerInstanceSymbolOp>(instance))
      return;
    if (instance->hasAttr("configuration") ||
        instance->hasAttr("is_from_bind") ||
        instance->hasAttr("is_below_bind") ||
        instance->hasAttr("is_bind_target"))
      instances.push_back(instance);
  });
  llvm::sort(instances, [](Operation *lhs, Operation *rhs) {
    return lhs->getAttrOfType<StringAttr>("hierarchical_name").getValue() <
           rhs->getAttrOfType<StringAttr>("hierarchical_name").getValue();
  });

  for (Operation *instance : instances) {
    output
        << "binding "
        << instance->getAttrOfType<StringAttr>("hierarchical_name").getValue()
        << " -> "
        << instance->getAttrOfType<StringAttr>("selected_cell").getValue();
    if (instance->getAttrOfType<BoolAttr>("is_from_bind"))
      output << " from-bind";
    if (instance->getAttrOfType<BoolAttr>("is_below_bind"))
      output << " below-bind";
    if (instance->getAttrOfType<BoolAttr>("is_bind_target"))
      output << " bind-target";
    if (StringAttr config =
            instance->getAttrOfType<StringAttr>("configuration"))
      output << " config=" << config.getValue() << " root="
             << instance->getAttrOfType<StringAttr>("configuration_root")
                    .getValue();
    if (ArrayAttr liblist =
            instance->getAttrOfType<ArrayAttr>("configuration_liblist")) {
      output << " liblist=[";
      llvm::interleaveComma(liblist, output, [&](Attribute library) {
        output << cast<StringAttr>(library).getValue();
      });
      output << ']';
    }
    if (StringAttr kind =
            instance->getAttrOfType<StringAttr>("configuration_rule_kind")) {
      output << " rule=" << kind.getValue();
      auto range = cast<talos::ir::SourceRangeType>(
          instance->getAttrOfType<TypeAttr>("configuration_rule_source_range")
              .getValue());
      output << '@' << sys::path::filename(range.getStartFile()) << ':'
             << range.getStartLine() << ':' << range.getStartColumn();
    }
    output << '\n';
  }
}

static talos::frontend::FrontendOptions
buildFrontendOptions(const InputArgList &args, bool &valid,
                     const talos::driver::DriverConfiguration &config) {
  talos::frontend::FrontendOptions options;
  // Split only the conventional '+' aliases. A canonical -I or -D value may
  // itself contain '+' (a directory name or an arithmetic macro expression).
  auto appendPreprocessorValues = [&](unsigned option, StringRef plusSpelling,
                                      StringRef description,
                                      std::vector<std::string> &values) {
    for (Arg *arg : args.filtered(option)) {
      arg->claim();
      const Arg *alias = arg->getAlias();
      if (!alias || alias->getSpelling() != plusSpelling) {
        values.emplace_back(arg->getValue());
        continue;
      }
      SmallVector<StringRef> entries;
      StringRef(arg->getValue())
          .split(entries, '+', /*MaxSplit=*/-1, /*KeepEmpty=*/true);
      for (StringRef entry : entries) {
        if (entry.empty()) {
          emitDriverError(Twine("empty ") + description + " in '" +
                          alias->getAsString(args) + "'");
          valid = false;
          continue;
        }
        values.emplace_back(entry);
      }
    }
  };
  appendPreprocessorValues(OPT_I, "+incdir+", "include directory",
                           options.includeDirs);
  options.includeSystemDirs = args.getAllArgValues(OPT_isystem);
  appendPreprocessorValues(OPT_D, "+define+", "macro definition",
                           options.defines);
  options.undefines = args.getAllArgValues(OPT_U);
  options.libDirs = args.getAllArgValues(OPT_y);
  for (Arg *arg : args.filtered(OPT_Y)) {
    arg->claim();
    StringRef value = arg->getValue();

    // The conventional +libext+ spelling carries an ordered '+'-separated
    // list in its joined value. Keep that order when translating to slang's
    // canonical one-extension-per-argument form. A plain -Y value remains a
    // single extension, even if a platform permits '+' in a filename suffix.
    const Arg *alias = arg->getAlias();
    bool isPlusList = alias && alias->getSpelling() == "+libext+";
    SmallVector<StringRef> extensions;
    if (isPlusList)
      value.split(extensions, '+', /*MaxSplit=*/-1, /*KeepEmpty=*/true);
    else
      extensions.push_back(value);

    for (StringRef extension : extensions) {
      if (extension.empty()) {
        emitDriverError(
            Twine("empty module library extension in '") +
            (isPlusList ? alias->getAsString(args) : arg->getAsString(args)) +
            "'");
        valid = false;
        continue;
      }
      options.libExts.emplace_back(extension);
    }
  }
  for (Arg *arg : args.filtered(OPT_v, OPT_libmap)) {
    arg->claim();
    options.libraryInputs.push_back(
        {arg->getOption().matches(OPT_v)
             ? talos::frontend::LibraryInputKind::File
             : talos::frontend::LibraryInputKind::Map,
         arg->getValue()});
  }
  options.topModules = args.getAllArgValues(OPT_top_EQ);
  options.paramOverrides = args.getAllArgValues(OPT_G);
  options.warningOptions = args.getAllArgValues(OPT_W);
  options.suppressWarningsPaths =
      args.getAllArgValues(OPT_suppress_warnings_EQ);

  options.singleUnit = args.hasArg(OPT_single_unit);
  options.twoState = args.hasArg(OPT_two_state);
  options.librariesInheritMacros = args.hasArg(OPT_libraries_inherit_macros);
  options.allowUseBeforeDeclare = args.hasArg(OPT_allow_use_before_declare);
  options.ignoreUnknownModules = args.hasArg(OPT_ignore_unknown_modules);
  if (const Arg *arg = args.getLastArg(OPT_timescale_EQ))
    options.timeScale = arg->getValue();
  StringRef timing = args.getLastArgValue(OPT_timing_EQ, "typ");
  if (timing != "min" && timing != "typ" && timing != "max") {
    emitDriverError(Twine("unsupported min:typ:max selection '") + timing +
                    "'; expected min, typ, or max");
    valid = false;
  }
  options.minTypMax = timing == "min"   ? talos::frontend::MinTypMax::Min
                      : timing == "max" ? talos::frontend::MinTypMax::Max
                                        : talos::frontend::MinTypMax::Typ;

  valid &= parseUnsignedOption(args, OPT_max_include_depth_EQ,
                               "--max-include-depth", options.maxIncludeDepth);
  valid &= parseUnsignedOption(args, OPT_error_limit_EQ, "--error-limit",
                               options.errorLimit);

  StringRef standard = args.getLastArgValue(OPT_std_EQ, "1800-2023");
  if (standard != "1800-2017" && standard != "1800-2023") {
    emitDriverError(Twine("unsupported SystemVerilog revision '") + standard +
                    "'; expected 1800-2017 or 1800-2023");
    valid = false;
  }
  options.languageVersion =
      standard == "1800-2017" ? talos::frontend::LanguageVersion::IEEE1800_2017
                              : talos::frontend::LanguageVersion::IEEE1800_2023;
  for (std::string argument : args.getAllArgValues(OPT_Xslang))
    options.slangArgs.push_back(std::move(argument));
  options.sdfLimits = config.sdfLimits;
  return options;
}

/// Release the failed compilation before replanning. Only the rejected
/// function names and the standard input survive into the next context.
static constexpr int genericSchedulerRetryStatus = -1;
static constexpr int checkpointRetryStatus = -2;

static int executeCompilation(const InputArgList &args,
                              const talos::driver::DriverConfiguration &config,
                              std::optional<std::string> &standardInput,
                              llvm::StringSet<> &rejected,
                              bool genericSchedulerRetry = false) {
  SmallVector<std::string> inputs;
  for (const Arg *arg : args.filtered(OPT_INPUT))
    inputs.emplace_back(arg->getValue());
  for (const Arg *arg : args.filtered(OPT__DASH_DASH))
    for (const char *value : arg->getValues())
      inputs.emplace_back(value);

  bool valid = true;
  talos::frontend::FrontendOptions frontendOptions =
      buildFrontendOptions(args, valid, config);
  frontendOptions.standardInputCache = &standardInput;
  // The first attempt reported these already.
  bool retry = genericSchedulerRetry || !rejected.empty();
  frontendOptions.warningsAlreadyReported = retry;
  // Command files were already spliced into argv, so anything they contributed
  // is present here as an ordinary input.
  if (inputs.empty()) {
    emitDriverError("no input files");
    valid = false;
  }
  if (std::count(inputs.begin(), inputs.end(), "-") > 1) {
    emitDriverError("standard input may only appear once");
    valid = false;
  }
  if (!valid)
    return 1;

  std::optional<uint32_t> requestedWorkers;
  valid &=
      parseUnsignedOption(args, OPT_threads_EQ, "--threads", requestedWorkers);
  if (requestedWorkers && *requestedWorkers == 0) {
    emitDriverError("--threads must be greater than zero");
    valid = false;
  }
  if (requestedWorkers && *requestedWorkers > 65535) {
    emitDriverError("--threads exceeds the generated lane ID limit (65535)");
    valid = false;
  }
  std::optional<uint32_t> compilerThreads;
  valid &= parseUnsignedOption(args, OPT_compile_threads_EQ,
                               "--compile-threads", compilerThreads);
  if (compilerThreads && *compilerThreads == 0) {
    emitDriverError("--compile-threads must be greater than zero");
    valid = false;
  }
  talos::driver::PassIRDumpOptions irDump;
  irDump.before = args.getLastArgValue(OPT_dump_ir_before_EQ).str();
  irDump.after = args.getLastArgValue(OPT_dump_ir_after_EQ).str();
  irDump.path = args.getLastArgValue(OPT_dump_ir_path_EQ).str();
  if (irDump.enabled() == irDump.path.empty()) {
    emitDriverError(irDump.enabled()
                        ? "--dump-ir-before/--dump-ir-after need --dump-ir-path"
                        : "--dump-ir-path needs --dump-ir-before or "
                          "--dump-ir-after");
    valid = false;
  }
  // A dump ends the compile at its pass, so a compile that finishes ran no
  // pass the dump names.
  auto reportUndumpedPass = [&] {
    if (!irDump.enabled())
      return false;
    std::string requested = !irDump.before.empty()
                                ? "--dump-ir-before=" + irDump.before
                                : "--dump-ir-after=" + irDump.after;
    emitDriverError(requested + " names no pass of this compile");
    return true;
  };
  std::string coverageConfigContents;
  if (StringRef path = args.getLastArgValue(OPT_coverage_config_EQ);
      !path.empty())
    valid &= validateCoverageConfiguration(path, coverageConfigContents);
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
  if (compilerThreads && *compilerThreads != 1) {
    emitDriverError(
        "--compile-threads must be 1 in a single-threaded wasm compiler");
    valid = false;
  }
  // Construct MLIRContext with threading disabled. Its native default creates
  // a worker pool before any pass runs, which Emscripten cannot provide in a
  // module built without pthread support.
  compilerThreads = 1;
#endif
  StringRef vpiMode = args.getLastArgValue(OPT_vpi_EQ, "off");
  if (vpiMode != "off" && vpiMode != "read" && vpiMode != "full") {
    emitDriverError(Twine("unsupported VPI mode '") + vpiMode +
                    "'; expected off, read, or full");
    valid = false;
  }
  // The default is whichever target this build can produce; a wasm build of
  // the compiler has no native ELF backend linked in.
  StringRef targetName =
      args.getLastArgValue(OPT_target_EQ, TALOS_DEFAULT_TARGET);
  if (targetName != "native" && targetName != "wasm32") {
    emitDriverError(Twine("unsupported target '") + targetName +
                    "'; expected native or wasm32");
    valid = false;
  }
  if (targetName != "wasm32" && args.hasArg(OPT_sysroot_EQ)) {
    emitDriverError("--sysroot is only valid with --target=wasm32");
    valid = false;
  }
  StringRef executionTier =
      args.getLastArgValue(OPT_execution_tier_EQ, "native");
  if (executionTier != "native" && executionTier != "bytecode") {
    emitDriverError(Twine("unsupported execution tier '") + executionTier +
                    "'; expected native or bytecode");
    valid = false;
  }
  StringRef bytecodeScope =
      args.getLastArgValue(OPT_bytecode_scope_EQ, "required");
  if (bytecodeScope != "required" && bytecodeScope != "all") {
    emitDriverError(Twine("unsupported bytecode scope '") + bytecodeScope +
                    "'; expected required or all");
    valid = false;
  }
  StringRef rankName = args.getLastArgValue(OPT_native_rank_EQ, "heuristic");
  auto nativeRank = talos::analysis::NativeRankStrategy::Heuristic;
  if (rankName == "z3") {
    nativeRank = talos::analysis::NativeRankStrategy::Z3;
    if (!talos::analysis::hasZ3NativeRankAnalysis()) {
      emitDriverError("native rank strategy 'z3' requires TALOS_ENABLE_Z3");
      valid = false;
    }
  } else if (rankName != "heuristic") {
    emitDriverError(Twine("unsupported native rank strategy '") + rankName +
                    "'; expected heuristic or z3");
    valid = false;
  }
  StringRef nativeScheduler =
      genericSchedulerRetry
          ? StringRef("generic")
          : args.getLastArgValue(OPT_native_scheduler_EQ, "auto");
  if (!rejected.empty() && nativeScheduler == "eval")
    nativeScheduler = "auto";
  if (!talos::schedule::symbolizeNativeSchedulerMode(nativeScheduler)) {
    emitDriverError(Twine("unsupported native scheduler '") + nativeScheduler +
                    "'; expected auto, generic, aot, or eval");
    valid = false;
  }
  StringRef staticSpecialization =
      args.getLastArgValue(OPT_static_specialization_EQ, "auto");
  if (staticSpecialization != "auto" && staticSpecialization != "off" &&
      staticSpecialization != "on") {
    emitDriverError(Twine("unsupported static specialization '") +
                    staticSpecialization + "'; expected auto, off, or on");
    valid = false;
  }
  if (nativeScheduler == "aot" && vpiMode == "full" &&
      staticSpecialization == "off") {
    emitDriverError("native AOT scheduling with writable VPI requires static "
                    "specialization");
    valid = false;
  }
  StringRef forwardCopies = args.getLastArgValue(OPT_forward_copies_EQ, "on");
  if (forwardCopies != "on" && forwardCopies != "off" &&
      forwardCopies != "census") {
    emitDriverError(Twine("unsupported forward copies '") + forwardCopies +
                    "'; expected on, off, or census");
    valid = false;
  }
  StringRef nbaQueue = args.getLastArgValue(OPT_nba_queue_EQ, "auto");
  if (nbaQueue != "auto" && nbaQueue != "generic") {
    emitDriverError(Twine("unsupported NBA queue '") + nbaQueue +
                    "'; expected auto or generic");
    valid = false;
  }
  StringRef clockedKernels =
      args.getLastArgValue(OPT_clocked_kernels_EQ, "deferred");
  if (clockedKernels != "off" && clockedKernels != "immediate" &&
      clockedKernels != "deferred") {
    emitDriverError(Twine("unsupported clocked kernels '") + clockedKernels +
                    "'; expected off, immediate, or deferred");
    valid = false;
  }
  StringRef observedKernels =
      args.getLastArgValue(OPT_observed_kernels_EQ, "on");
  if (observedKernels != "on" && observedKernels != "off") {
    emitDriverError(Twine("unsupported observed kernels '") + observedKernels +
                    "'; expected on or off");
    valid = false;
  }
  StringRef activeHandoffs =
      args.getLastArgValue(OPT_active_handoffs_EQ, "eval");
  if (activeHandoffs != "eval" && activeHandoffs != "runtime") {
    emitDriverError(Twine("unsupported active handoffs '") + activeHandoffs +
                    "'; expected eval or runtime");
    valid = false;
  }
  if (const Arg *coverage = args.getLastArg(OPT_coverage, OPT_coverage_EQ)) {
    if (coverage->getOption().matches(OPT_coverage_EQ)) {
      SmallVector<StringRef> metrics;
      StringRef(coverage->getValue())
          .split(metrics, ',', -1,
                 /*KeepEmpty=*/true);
      llvm::StringSet<> seen;
      for (StringRef metric : metrics) {
        if ((metric != "line" && metric != "toggle" && metric != "functional" &&
             metric != "assertion" && metric != "fsm") ||
            !seen.insert(metric).second) {
          emitDriverError(
              Twine("invalid --coverage metric list '") + coverage->getValue() +
              "'; expected unique line,toggle,functional,assertion,fsm names");
          valid = false;
          break;
        }
      }
    }
  }
  (void)args.getLastArgValue(OPT_coverage_config_EQ);
  for (StringRef mapping : args.getAllArgValues(OPT_coverage_prefix_map_EQ)) {
    size_t equal = mapping.find('=');
    if (equal == StringRef::npos || equal == 0) {
      emitDriverError(Twine("invalid --coverage-prefix-map '") + mapping +
                      "'; expected <from>=<to>");
      valid = false;
    }
  }
  std::optional<uint32_t> pulseRejectPercent;
  std::optional<uint32_t> pulseErrorPercent;
  valid &= parseUnsignedOption(args, OPT_pulse_reject_percent_EQ,
                               "--pulse-reject-percent", pulseRejectPercent);
  valid &= parseUnsignedOption(args, OPT_pulse_error_percent_EQ,
                               "--pulse-error-percent", pulseErrorPercent);
  if ((pulseRejectPercent && *pulseRejectPercent > 100) ||
      (pulseErrorPercent && *pulseErrorPercent > 100)) {
    emitDriverError("global pulse percentages must be between 0 and 100");
    valid = false;
  }
  uint32_t effectivePulseReject = pulseRejectPercent.value_or(100);
  uint32_t effectivePulseError = pulseErrorPercent.value_or(100);
  if (effectivePulseError < effectivePulseReject) {
    // IEEE 1800-2023 30.7.2 requires a diagnostic and defines recovery by
    // raising the error percentage to the reject percentage. Command-line
    // compilation treats that required error as fatal, consistently with
    // source semantic errors, rather than silently changing pulse behavior.
    emitDriverError(
        "--pulse-error-percent cannot be less than --pulse-reject-percent");
    valid = false;
  }
  StringRef globalPulseStyle = args.getLastArgValue(OPT_pulse_style_EQ, "");
  StringRef globalCancelledPulses =
      args.getLastArgValue(OPT_cancelled_pulses_EQ, "");
  uint32_t optLevel = 3;
  if (const Arg *optimization =
          args.getLastArg(OPT_O0, OPT_O1, OPT_O2, OPT_O3)) {
    if (optimization->getOption().matches(OPT_O0))
      optLevel = 0;
    else if (optimization->getOption().matches(OPT_O1))
      optLevel = 1;
    else if (optimization->getOption().matches(OPT_O2))
      optLevel = 2;
  }
  if (!valid)
    return 1;
  uint32_t resolvedCompilerThreads = compilerThreads.value_or(
      std::max(1u, llvm::hardware_concurrency().compute_thread_count()));
  frontendOptions.numThreads = resolvedCompilerThreads;
  frontendOptions.pulseRejectPercent = effectivePulseReject;
  frontendOptions.pulseErrorPercent = effectivePulseError;
  frontendOptions.collectCoverageSourceFiles =
      args.hasArg(OPT_coverage, OPT_coverage_EQ);

  const Arg *action = args.getLastArg(
      OPT_E, OPT_dump_tokens, OPT_emit_raw_talos, OPT_emit_bindings,
      OPT_emit_talos, OPT_emit_sim, OPT_emit_schedule, OPT_c, OPT_emit_llvm,
      OPT_emit_dpi_header);
  bool preprocess = action && action->getOption().matches(OPT_E);
  bool dumpTokens = action && action->getOption().matches(OPT_dump_tokens);
  bool emitRawTalos = action && action->getOption().matches(OPT_emit_raw_talos);
  bool emitBindings = action && action->getOption().matches(OPT_emit_bindings);
  bool emitSim = action && action->getOption().matches(OPT_emit_sim);
  bool emitSchedule = action && action->getOption().matches(OPT_emit_schedule);
  bool emitObject = action && action->getOption().matches(OPT_c);
  bool emitLLVM = action && action->getOption().matches(OPT_emit_llvm);
  bool emitDPIHeader =
      action && action->getOption().matches(OPT_emit_dpi_header);
  bool native = !action || emitObject || emitLLVM;
  if (args.hasArg(OPT_native_rank_EQ) && !native) {
    emitDriverError("--native-rank is only valid for native code generation");
    valid = false;
  }
  if (native && requestedWorkers.value_or(1) != 1) {
    emitDriverError(
        "native executable generation currently requires --threads=1");
    valid = false;
  }
  if (!native && executionTier != "native") {
    emitDriverError(
        "--execution-tier is only valid for native executable generation");
    valid = false;
  }
  if (!native && args.hasArg(OPT_native_scheduler_EQ)) {
    emitDriverError(
        "--native-scheduler is only valid for native executable generation");
    valid = false;
  }
  if (!valid)
    return 1;

  SmallVector<std::string> svLibraries;
  if (targetName != "native" &&
      (args.hasArg(OPT_sv_lib) || args.hasArg(OPT_sv_liblist))) {
    emitDriverError("Annex J DPI libraries require --target=native");
    return 1;
  }
  if (!collectSVLibraryInputs(args, svLibraries))
    return 1;
  inputs.append(svLibraries);

  talos::driver::ClassifiedInputs classifiedInputs;
  const bool linkingExecutable = action == nullptr && targetName == "native";
  if (failed(talos::driver::classifyDirectInputs(inputs, linkingExecutable,
                                                 vpiMode, classifiedInputs)))
    return 1;
  if (classifiedInputs.systemVerilog.empty()) {
    emitDriverError(
        "at least one SystemVerilog input or command file is required");
    return 1;
  }
  inputs.assign(classifiedInputs.systemVerilog.begin(),
                classifiedInputs.systemVerilog.end());

  if (preprocess || dumpTokens) {
    FailureOr<std::string> text =
        preprocess
            ? talos::frontend::preprocessSystemVerilog(inputs, frontendOptions)
            : talos::frontend::listSystemVerilogTokens(inputs, frontendOptions);
    if (failed(text))
      return 1;
    std::string outputFilename = args.getLastArgValue(OPT_o, "-").str();
    std::error_code error;
    ToolOutputFile output(outputFilename, error, sys::fs::OF_None);
    if (error) {
      emitDriverError(Twine("could not open output '") + outputFilename +
                      "': " + error.message());
      return 1;
    }
    output.os() << *text;
    output.keep();
    return 0;
  }

  DialectRegistry registry;
  talos::registerContextCache(registry);
  registry.insert<
      talos::ir::TalosDialect, talos::cov::CoverageDialect,
      talos::dpi::DPIDialect, talos::native::NativeDialect,
      talos::runtime::TalosRuntimeDialect, talos::schedule::ScheduleDialect,
      talos::sim::TalosSimulationDialect, mlir::LLVM::LLVMDialect>();
  if (args.hasArg(OPT_saif_EQ, OPT_saif_input_EQ))
    registry.insert<talos::saif::SAIFDialect>();
  if (args.hasArg(OPT_upf))
    registry.insert<talos::upf::UPFDialect>();
  // Native executable links include the runtime that validates these bytes.
  if (linkingExecutable)
    talos::driver::registerTargetBackendServices(registry);
  // One explicitly sized pool is shared by all MLIR parallel pass adaptors.
  // Its lifetime encloses the context as required by MLIRContext.
  std::unique_ptr<llvm::DefaultThreadPool> compilerPool;
  // A single available worker has the same budget as --compile-threads=1.
  // Avoid scheduling parallel walks and teardown on a one-thread pool.
  bool useDefaultPool = !compilerThreads && resolvedCompilerThreads > 1;
  MLIRContext context(registry, useDefaultPool
                                    ? MLIRContext::Threading::ENABLED
                                    : MLIRContext::Threading::DISABLED);
  if (compilerThreads && *compilerThreads > 1) {
    llvm::ThreadPoolStrategy strategy =
        llvm::hardware_concurrency(*compilerThreads);
    strategy.Limit = true;
    compilerPool = std::make_unique<llvm::DefaultThreadPool>(strategy);
    context.setThreadPool(*compilerPool);
  }
  context.loadAllAvailableDialects();

  // MLIR only falls back to printing a diagnostic when it is an error and no
  // handler is registered, so without this every warning and remark a pass
  // emits -- and every note attached to an error -- is dropped on the floor.
  // Print all of them.
  //
  // An error also fails the compile when the pass that reported it went on and
  // succeeded. Passes may report from several threads.
  std::atomic<bool> reportedError = false;
  context.getDiagEngine().registerHandler([&](Diagnostic &diagnostic) {
    if (diagnostic.getSeverity() == DiagnosticSeverity::Error)
      reportedError = true;
    if (retry && diagnostic.getSeverity() != DiagnosticSeverity::Error)
      return success();
    std::function<void(Diagnostic &)> print = [&](Diagnostic &entry) {
      llvm::raw_ostream &os = llvm::errs();
      // The same form as in the messages of the frontend.
      if (auto place =
              entry.getLocation()->findInstanceOf<mlir::FileLineColLoc>())
        os << place.getFilename().getValue() << ':' << place.getLine() << ':'
           << place.getColumn() << ": ";
      else if (!llvm::isa<UnknownLoc>(entry.getLocation()))
        os << entry.getLocation() << ": ";
      switch (entry.getSeverity()) {
      case DiagnosticSeverity::Error:
        os << "error: ";
        break;
      case DiagnosticSeverity::Warning:
        os << "warning: ";
        break;
      case DiagnosticSeverity::Remark:
        os << "remark: ";
        break;
      case DiagnosticSeverity::Note:
        os << "note: ";
        break;
      }
      os << entry << '\n';
      for (Diagnostic &note : entry.getNotes())
        print(note);
      os.flush();
    };
    print(diagnostic);
    return success();
  });
  // A pass that fails without an error leaves the user nothing to act on.
  talos::driver::PassFailureRecord passFailure;
  auto reportSilentFailure = [&] {
    std::string pass = passFailure.get();
    if (reportedError || pass.empty())
      return;
    std::string message = "the design uses something that the compiler does "
                          "not support, but pass '" +
                          pass + "' did not report what it is";
    Location location = passFailure.getLocation(&context);
    if (isa<UnknownLoc>(location))
      emitDriverError(message);
    else
      emitError(location) << message;
  };

  frontendOptions.enableUPF = args.hasArg(OPT_upf);
  // Source IR can be lowered later with a different VPI profile.
  frontendOptions.collectVPIReflection =
      vpiMode != "off" || emitRawTalos || args.hasArg(OPT_emit_talos);
  // IEEE 1800-2023 36.9.1: VPI startup routines register user-defined system
  // tasks when the simulator starts. An executable link names every startup
  // library the simulator will run, so without one no call could ever bind;
  // any other VPI output may still be linked with one.
  frontendOptions.deferUserSystemTasks =
      vpiMode != "off" &&
      (!linkingExecutable ||
       llvm::any_of(classifiedInputs.sharedLibraries,
                    [](const auto &library) { return library.hasVPIStartup; }));
  const bool specializeRead = vpiMode == "read" && !action &&
                              targetName == "native" && optLevel &&
                              executionTier == "native" && !irDump.enabled() &&
                              classifiedInputs.sharedLibraries.empty();
  const bool checkFullVPIApplication =
      vpiMode == "full" && linkingExecutable && executionTier == "native" &&
      !irDump.enabled() && classifiedInputs.sharedLibraries.empty();
  bool noVPIApplication = false;
  // Reader reachability is a final-link fact. Preserve the requested contract
  // for reusable outputs and hosts that can attach a client later. VCD/EVCD
  // are independent HDL consumers (IEEE 1800-2023 21.7).
  auto collectVPIReflection = [&](const llvm::StringSet<> &dpiImports) {
    const bool reachable =
        talos::driver::mayHaveVPIReader(classifiedInputs, dpiImports);
    if (checkFullVPIApplication) {
      noVPIApplication = !reachable;
      if (noVPIApplication && args.hasArg(OPT_mlir_timing))
        errs() << "talos VPI: no reachable callback application in native link\n";
      return true;
    }
    if (reachable)
      return true;
    if (args.hasArg(OPT_mlir_timing))
      errs() << "talos VPI: no reachable reader in native link\n";
    // Remember that this is a read link even when it needs no reflection.
    noVPIApplication = true;
    vpiMode = "off";
    return false;
  };
  llvm::function_ref<bool(const llvm::StringSet<> &)> readerCheck;
  if (specializeRead || checkFullVPIApplication)
    readerCheck = collectVPIReflection;
  auto importedModule = talos::frontend::importSystemVerilog(
      inputs, context, frontendOptions, args.hasArg(OPT_mlir_verify_each),
      readerCheck);
  if (failed(importedModule))
    return 1;
  OwningOpRef<ModuleOp> module = std::move(*importedModule);
  if (noVPIApplication)
    talos::native::mark<talos::native::NoVPIApplication>(*module);
  if (!action && targetName == "native" && executionTier == "native" &&
      vpiMode == "read")
    talos::native::mark<talos::native::ReadableEvalState>(*module);
  if (args.hasArg(OPT_saif_input_EQ) && !args.hasArg(OPT_saif_EQ)) {
    emitDriverError("--saif-input requires --saif=<output.saif>");
    return 1;
  }
  if (const Arg *output = args.getLastArg(OPT_saif_EQ)) {
    StringRef path = output->getValue();
    if (path.empty()) {
      emitDriverError("--saif requires a nonempty output path");
      return 1;
    }
    talos::saif::set<talos::saif::Output>(*module,
                                          StringAttr::get(&context, path));
    for (StringRef input : args.getAllArgValues(OPT_saif_input_EQ)) {
      auto contents = MemoryBuffer::getFile(input);
      if (!contents) {
        emitDriverError(Twine("cannot read SAIF '") + input +
                        "': " + contents.getError().message());
        return 1;
      }
      auto imported =
          talos::frontend::importSAIF(input, (*contents)->getBuffer(), context);
      if (failed(imported))
        return 1;
      module->getBody()->getOperations().splice(
          module->getBody()->end(), (*imported)->getBody()->getOperations());
    }
  }
  auto upfPaths = args.getAllArgValues(OPT_upf);
  if (!upfPaths.empty()) {
    if (frontendOptions.twoState) {
      emitDriverError("UPF requires four-state simulation");
      return 1;
    }
    SmallString<256> upfResourceDir(driverExecutablePath);
    sys::path::remove_filename(upfResourceDir);
    sys::path::append(upfResourceDir, "..", "lib", "talos");
    sys::path::remove_dots(upfResourceDir, true);
    if (!sys::fs::is_directory(Twine(upfResourceDir) + "/tcl9.0"))
      upfResourceDir = TALOS_RESOURCE_DIR;
    if (failed(talos::executeUPF(*module, upfPaths, upfResourceDir,
                                 driverExecutablePath,
                                 args.hasArg(OPT_upf_allow_hdl_expressions),
                                 args.hasArg(OPT_upf_assume_powered_inputs))))
      return 1;
  }
  if (frontendOptions.twoState)
    talos::native::mark<talos::native::TwoState>(*module);
  if (args.hasArg(OPT_no_two_state_specialization))
    talos::native::mark<talos::native::DisableTwoStateSpecialization>(*module);

  if (pulseRejectPercent || pulseErrorPercent) {
    talos::sim::set<talos::sim::metadata::PulseRejectPercent>(
        (*module),
        IntegerAttr::get(IntegerType::get(&context, 32), effectivePulseReject));
    talos::sim::set<talos::sim::metadata::PulseErrorPercent>(
        (*module),
        IntegerAttr::get(IntegerType::get(&context, 32), effectivePulseError));
  }
  if (args.hasArg(OPT_no_negative_timing_checks))
    talos::sim::mark<talos::sim::metadata::NoNegativeTimingChecks>(*module);
  if (!globalPulseStyle.empty())
    talos::sim::set<talos::sim::metadata::PulseOnDetect>(
        (*module), BoolAttr::get(&context, globalPulseStyle == "ondetect"));
  if (!globalCancelledPulses.empty())
    talos::sim::set<talos::sim::metadata::PulseShowCancelled>(
        (*module), BoolAttr::get(&context, globalCancelledPulses == "show"));
  bool recordsTransitions = args.hasArg(OPT_saif_EQ), evalSchedule = false;
  if (const Arg *coverage = args.getLastArg(OPT_coverage, OPT_coverage_EQ)) {
    SmallVector<Attribute> metrics;
    if (coverage->getOption().matches(OPT_coverage)) {
      for (StringRef metric :
           {"line", "toggle", "functional", "assertion", "fsm"})
        metrics.push_back(StringAttr::get(&context, metric));
    } else {
      SmallVector<StringRef> selected;
      StringRef(coverage->getValue()).split(selected, ',');
      for (StringRef metric : selected)
        metrics.push_back(StringAttr::get(&context, metric));
    }
    // Toggle and FSM coverage record each transition, which the eval schedule
    // does not publish.
    recordsTransitions |= llvm::any_of(metrics, [](Attribute metric) {
      StringRef name = cast<StringAttr>(metric).getValue();
      return name == "toggle" || name == "fsm";
    });
    talos::cov::set<talos::cov::Metrics>((*module),
                                         ArrayAttr::get(&context, metrics));
  }
  if (!coverageConfigContents.empty())
    talos::cov::set<talos::cov::Config>(
        (*module), StringAttr::get(&context, coverageConfigContents));
  SmallVector<Attribute> prefixMaps;
  for (StringRef mapping : args.getAllArgValues(OPT_coverage_prefix_map_EQ))
    prefixMaps.push_back(StringAttr::get(&context, mapping));
  if (!prefixMaps.empty())
    talos::cov::set<talos::cov::PrefixMaps>(
        (*module), ArrayAttr::get(&context, prefixMaps));

  if (native) {
    if (failed(talos::driver::configureTargetLayout(
            *module, targetName == "wasm32"
                         ? talos::driver::TargetKind::Wasm
                         : talos::driver::TargetKind::Native)))
      return 1;
    talos::schedule::NativeSchedulerMode pipelineScheduler =
        *talos::schedule::symbolizeNativeSchedulerMode(nativeScheduler);
    if (pipelineScheduler == talos::schedule::NativeSchedulerMode::Auto) {
      // Selecting native execution explicitly still leaves the scheduler
      // on Auto. Plan the same actor slots here and in backend admission.
      if (executionTier != "bytecode")
        ::talos::schedule::set<
            ::talos::schedule::Field::NativeSchedulerAutoRequested>(
            (*module), UnitAttr::get(&context));
      pipelineScheduler = executionTier == "bytecode"
                              ? talos::schedule::NativeSchedulerMode::Generic
                              : talos::schedule::NativeSchedulerMode::Eval;
    }
    evalSchedule =
        !recordsTransitions &&
        pipelineScheduler == talos::schedule::NativeSchedulerMode::Eval;
    if (nbaQueue == "generic")
      ::talos::schedule::set<::talos::schedule::Field::ForceGenericNBA>(
          *module, UnitAttr::get(&context));
    ::talos::schedule::set<::talos::schedule::Field::NativeScheduler>(
        (*module), talos::schedule::NativeSchedulerModeAttr::get(
                       &context, pipelineScheduler));
  }

  if (!emitRawTalos && !emitBindings) {
    PassManager passManager(&context);
    // The driver validates pipeline boundaries. Rechecking the complete IR
    // after every internal pass repeatedly walks large elaborated designs;
    // talos-opt still verifies each pass when testing the transformations.
    passManager.enableVerifier(args.hasArg(OPT_mlir_verify_each));
    if (const llvm::opt::Arg *report =
            args.getLastArg(OPT_fallback_report_EQ)) {
      if (!fallbackReport.stream) {
        std::error_code error;
        fallbackReport.stream = std::make_unique<llvm::raw_fd_ostream>(
            report->getValue(), error, llvm::sys::fs::OF_Text);
        if (error) {
          fallbackReport.stream.reset();
          llvm::errs() << "talos: error: cannot open fallback report '"
                       << report->getValue() << "': " << error.message()
                       << '\n';
          return 1;
        }
        talos::native::setFallbackReportStream(fallbackReport.stream.get());
      }
      talos::native::mark<talos::native::FallbackReport>(*module);
    }
    if (args.hasArg(OPT_explain_scheduler))
      talos::native::mark<talos::native::ExplainScheduler>(*module);
    if (args.hasArg(OPT_debug_check_wakeups))
      talos::native::mark<talos::native::CheckWakeups>(*module);
    if (args.hasArg(OPT_mlir_timing)) {
      passManager.enableTiming();
      // Cohort fusion runs here, long before native lowering sets the same
      // marker. Body fusion is the one Tier-1 path that does not depend on
      // whole-design admission, so its planning decisions must be reportable
      // under the existing diagnostic flag rather than only its pass timing.
      talos::native::mark<talos::native::DebugTiming>(*module);
    }
    talos::driver::addPassIRDump(passManager, irDump);
    talos::driver::recordPassFailure(passManager, &passFailure);
    passManager.addPass(talos::createFinalizeTalosASTPass());
    if (emitSim || emitSchedule || native) {
      talos::TalosToSimulationPipelineOptions simOptions;
      simOptions.workers = requestedWorkers.value_or(1);
      simOptions.vpi = vpiMode;
      simOptions.optLevel = optLevel;
      // Eval and AOT selection need the verified static-state/NBA and
      // superstep plans even at O0, whether the scheduler is requested
      // explicitly or selected by the native backend's auto scheduler,
      // which without the plans can never select eval. Other outputs
      // follow optimization level; an explicit "off" remains
      // authoritative.
      simOptions.staticSpecialization =
          staticSpecialization == "auto" &&
                  (nativeScheduler == "eval" || nativeScheduler == "aot" ||
                   (native && nativeScheduler == "auto")) &&
                  executionTier != "bytecode"
              ? "on"
              : staticSpecialization;
      simOptions.earlySymbolDCE = true;
      simOptions.clockedKernels =
          nbaQueue == "generic" ? "off" : clockedKernels;
      simOptions.forwardCopies = forwardCopies;
      simOptions.upf = !upfPaths.empty();
      simOptions.pruneVPIInventory = native;
      // Match the backend's closed executable authority, without enabling
      // unrelated native lowering decisions early. Reusable IR/object
      // outputs must retain their open-world host mutation contract.
      simOptions.closedModel = native && targetName == "native" &&
                               !emitObject && !emitLLVM && optLevel > 0;
      simOptions.observedKernels = observedKernels == "on";
      simOptions.evalHandoffs = activeHandoffs == "eval";
      simOptions.bytecode = executionTier == "bytecode";
      simOptions.evalSchedule = evalSchedule;
      talos::buildTalosToSimulationPipeline(passManager, simOptions);
    }
    if (failed(passManager.run(*module)) || failed(verify(*module))) {
      reportSilentFailure();
      return 1;
    }
  }

  bool hasDPI = false;
  talos::sim::forEachDesignOp(
      *module, [&](talos::sim::SimCodeUnitDeclOp declaration) {
        hasDPI |= talos::dpi::has<talos::dpi::Import>(declaration) ||
                  talos::dpi::has<talos::dpi::Export>(declaration);
      });
  if (native && targetName == "wasm32") {
    if (hasDPI) {
      emitDriverError(
          "DPI is unavailable for the wasm32 target; use --target=native");
      return 1;
    }
  }

  if (native) {
    talos::driver::NativeOutputOptions nativeOptions;
    nativeOptions.kind = emitObject ? talos::driver::NativeOutputKind::Object
                         : emitLLVM
                             ? talos::driver::NativeOutputKind::LLVMIR
                             : talos::driver::NativeOutputKind::Executable;
    nativeOptions.outputPath = args.getLastArgValue(OPT_o, emitObject ? "a.o"
                                                           : emitLLVM ? "-"
                                                                      : "a.out")
                                   .str();
    nativeOptions.explicitSysroot = args.getLastArgValue(OPT_sysroot_EQ).str();
    nativeOptions.executablePath = driverExecutablePath;
    nativeOptions.nativeLinkInputs =
        std::move(classifiedInputs.nativeLinkInputs);
    nativeOptions.sharedLibraryInputs =
        std::move(classifiedInputs.sharedLibraries);
    nativeOptions.dpi = hasDPI || !nativeOptions.sharedLibraryInputs.empty();
    nativeOptions.vpi = vpiMode.str();
    nativeOptions.bytecodeScope = bytecodeScope.str();
    nativeOptions.nativeScheduler = nativeScheduler.str();
    nativeOptions.nativeRank = nativeRank;
    nativeOptions.thinLTOCacheDir =
        args.getLastArgValue(OPT_thinlto_cache_dir_EQ).str();
    nativeOptions.bytecode = executionTier == "bytecode";
    nativeOptions.optLevel = optLevel;
    nativeOptions.noLTO = args.hasFlag(OPT_fno_lto, OPT_flto, true);
    nativeOptions.timing = args.hasArg(OPT_mlir_timing);
    nativeOptions.verifyEach = args.hasArg(OPT_mlir_verify_each);
    nativeOptions.debugNativeExecutionCounts =
        args.hasArg(OPT_debug_native_execution_counts);
    nativeOptions.irDump = irDump;
    nativeOptions.passFailure = &passFailure;
    nativeOptions.compileThreads = resolvedCompilerThreads;
    nativeOptions.target = targetName == "wasm32"
                               ? talos::driver::TargetKind::Wasm
                               : talos::driver::TargetKind::Native;
    // A late rejection is an implementation detail, also for an explicitly
    // selected eval schedule. Replan with Auto so a lost last executor or
    // ownership proof can still take the ordinary scheduler.
    if (nativeScheduler == "auto" || nativeScheduler == "eval")
      talos::schedule::set<talos::schedule::Field::EvalClosureRetryAllowed>(
          *module, UnitAttr::get(&context));
    auto retryGeneric = [&](StringRef reason) {
      talos::native::reportFallback(*module, {"aot-disabled",
                                              "generic-scheduler-retry",
                                              {},
                                              module->getLoc(),
                                              std::nullopt,
                                              reason.str()});
      if (nativeOptions.timing)
        errs() << "note: " << reason
               << "; compiling again with the generic scheduler\n";
      return genericSchedulerRetryStatus;
    };
    // Match only exact symbols. A generated clone or coordinator can have
    // no simulation counterpart. Exclusions only request more checkpoints,
    // and the new plan must pass the same ownership and closure checks.
    if (!rejected.empty() && !genericSchedulerRetry) {
      bool matched = false;
      talos::sim::forEachDesignOp(*module, [&](talos::sim::SimFuncOp fn) {
        if (rejected.contains(fn.getSymName())) {
          talos::schedule::set<talos::schedule::Field::EvalClosureRejected>(
              fn, UnitAttr::get(&context));
          matched = true;
        }
      });
      if (!matched)
        return retryGeneric("no simulation function matches the rejected call");
    }
    if (succeeded(talos::driver::emitTargetOutput(*module, nativeOptions)))
      return reportUndumpedPass() || reportedError ? 1 : 0;
    if (talos::schedule::has<talos::schedule::Field::EvalClosureRejected>(
            *module)) {
      if (!retry) {
        for (auto fn : module->getOps<LLVM::LLVMFuncOp>())
          if (talos::schedule::has<talos::schedule::Field::EvalClosureRejected>(
                  fn)) {
            rejected.insert(fn.getSymName());
            // A two-state body can stand for its source, which is gone then.
            if (auto source = talos::schedule::get<
                    talos::schedule::Field::EvalFourStateSource>(fn))
              rejected.insert(source.getValue());
          }
        if (!rejected.empty()) {
          if (nativeOptions.timing)
            errs() << "note: eval call closure check failed; replanning with "
                      "runtime checkpoints\n";
          return checkpointRetryStatus;
        }
      }
      return retryGeneric("eval call closure check failed");
    }
    if (talos::schedule::has<talos::schedule::Field::EvalOwnershipRejected>(
            *module)) {
      if (nativeOptions.timing)
        errs() << "note: partial eval ownership failed after static NBA "
                  "lowering; compiling again with the generic scheduler\n";
      return genericSchedulerRetryStatus;
    }
    reportSilentFailure();
    return 1;
  }

  std::string outputFilename = args.getLastArgValue(OPT_o, "-").str();
  std::error_code error;
  ToolOutputFile output(outputFilename, error, sys::fs::OF_None);
  if (error) {
    emitDriverError(Twine("could not open output '") + outputFilename +
                    "': " + error.message());
    return 1;
  }

  if (emitBindings) {
    writeBindingReport(*module, output.os());
  } else if (emitDPIHeader) {
    if (failed(writeDPIHeader(*module, output.os())))
      return 1;
  } else if (emitSchedule) {
    StringRef format = args.getLastArgValue(OPT_schedule_format_EQ, "mlir");
    if (format != "mlir" && format != "json") {
      emitDriverError("schedule format must be mlir or json");
      return 1;
    }
    llvm::json::Array graphs;
    for (talos::sim::SimDesignOp design :
         module->getBody()->getOps<talos::sim::SimDesignOp>()) {
      auto graph = talos::schedule::getComputeGraph(design);
      if (!graph) {
        emitDriverError("simulation lowering produced no compute graph");
        return 1;
      }
      if (format == "json") {
        SymbolTable symbols(design);
        graphs.push_back(talos::schedule::exportGraph(
            graph, design.getSymName(), [&](auto fragment) {
              return scheduleSourceLocation(symbols, fragment);
            }));
        continue;
      }
      output.os() << "schedule @" << design.getSymName() << ' ';
      Attribute(graph).print(output.os());
      if (args.hasArg(OPT_mlir_print_debuginfo))
        printScheduleSourceLocations(design, graph, output.os());
      output.os() << '\n';
    }
    if (format == "json")
      output.os() << llvm::json::Value(
                         llvm::json::Object{{"schema", "schedule"},
                                            {"version", 1},
                                            {"graphs", std::move(graphs)}})
                  << '\n';

  } else {
    OpPrintingFlags printingFlags;
    if (args.hasArg(OPT_mlir_print_debuginfo))
      printingFlags.enableDebugInfo();
    module->print(output.os(), printingFlags);
    output.os() << '\n';
  }
  if (reportUndumpedPass() || reportedError)
    return 1;
  output.keep();
  return 0;
}

} // namespace

int talos::driver::runTalosDriver(int argc, char **argv,
                                  const DriverConfiguration &config) {
  driverExecutablePath = sys::fs::getMainExecutable(
      argv[0], reinterpret_cast<void *>(&runTalosDriver));
  const OptTable &optionTable = talos::driver::getDriverOptTable();

  BumpPtrAllocator allocator;
  StringSaver saver(allocator);

  SmallVector<const char *> arguments(argv, argv + argc);
  SmallVector<std::string> activeCommandFiles;
  if (!expandCommandFiles(arguments, saver, activeCommandFiles))
    return 1;

  bool parseFailed = false;
  InputArgList args =
      optionTable.parseArgs(static_cast<int>(arguments.size()),
                            const_cast<char *const *>(arguments.data()),
                            OPT_UNKNOWN, saver, [&](StringRef msg) {
                              emitDriverError(msg);
                              parseFailed = true;
                            });
  if (parseFailed)
    return 1;

  if (args.hasArg(OPT_help) || args.hasArg(OPT_help_hidden)) {
    optionTable.printHelp(outs(), "talos [options] <input files>",
                          "Talos ahead-of-time SystemVerilog compiler",
                          args.hasArg(OPT_help_hidden));
    return 0;
  }
  if (args.hasArg(OPT_version)) {
    outs() << "talos version " << TALOS_VERSION_STRING << '\n'
           << talos::frontend::getSlangVersion() << '\n';
    return 0;
  }
  if (args.hasArg(OPT_print_resource_dir)) {
    SmallString<256> installed(driverExecutablePath);
    sys::path::remove_filename(installed);
    sys::path::append(installed, "..", "lib", "talos");
    sys::path::remove_dots(installed, true);
    if (sys::fs::is_directory(Twine(installed) + "/include"))
      outs() << installed << '\n';
    else
      outs() << TALOS_RESOURCE_DIR << '\n';
    return 0;
  }
  if (args.hasArg(OPT_print_host_c_runtime)) {
#if TALOS_HAS_HOST_C_RUNTIME
    FailureOr<talos::driver::HostCRuntimeInputs> inputs =
        talos::driver::discoverHostCRuntime();
    if (failed(inputs))
      return 1;
    outs() << "dynamic-linker=" << inputs->dynamicLinker << '\n'
           << "crt1=" << inputs->crt1 << '\n'
           << "crti=" << inputs->crti << '\n'
           << "crtn=" << inputs->crtn << '\n'
           << "libc=" << inputs->libc << '\n'
           << "libm=" << inputs->libm << '\n';
    return 0;
#else
    emitDriverError("host C-runtime discovery is unavailable in this build");
    return 1;
#endif
  }

  std::optional<std::string> standardInput;
  llvm::StringSet<> rejected;
  int status = executeCompilation(args, config, standardInput, rejected);
  if (status == checkpointRetryStatus)
    status = executeCompilation(args, config, standardInput, rejected);
  if (status == genericSchedulerRetryStatus)
    status = executeCompilation(args, config, standardInput, rejected,
                                /*genericSchedulerRetry=*/true);
  // A reusable Emscripten module does not exit after callMain(), so its libc
  // streams do not get the process-exit flush a native invocation receives.
  // Flush explicitly to deliver linker diagnostics to print/printErr.
  outs().flush();
  errs().flush();
  return status;
}
