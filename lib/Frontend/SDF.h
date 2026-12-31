//===- SDF.h - The $sdf_annotate calls of a design ------------*- C++ -*-===//
//
// Private frontend support for SDF: the calls, their arguments and files.
// FrontendSDF.cpp applies them.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_FRONTEND_SDF_H
#define TALOS_LIB_FRONTEND_SDF_H

#include "talos/Frontend/SDF.h"
#include "talos/Runtime/SDFRecords.h"

#include "llvm/ADT/StringMap.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace slang {
class SourceManager;
namespace ast {
class CallExpression;
class Compilation;
class Expression;
class InstanceSymbol;
class Symbol;
} // namespace ast
} // namespace slang

namespace talos::frontend {

/// The condition `expression` of a path or timing check as SDF compares it
/// (sdf::PathCondition::sourceText).
std::string getSDFConditionText(const slang::ast::Symbol &scope,
                                const slang::ast::Expression &expression);

/// A call of $sdf_annotate (IEEE 1800-2023 32.9).
struct SDFCall {
  const slang::ast::CallExpression *call = nullptr;
  const slang::ast::InstanceSymbol *scope = nullptr;
  /// The call runs during simulation, so the runtime annotates.
  bool late = false;
  /// Table 32-5: the member of min:typ:max, and whether it is the one that the
  /// tool selects.
  unsigned corner = 1;
  bool followsTool = false;
  /// Table 32-6: the member of the file to use for each corner.
  std::optional<unsigned> sourceCorner;
  /// One for each corner, or empty.
  std::array<std::string, 3> factors;
  std::string logPath;
  std::string filename;
};

/// Keeps parsed files for reuse up to the cache limits. A cache miss never
/// prevents the compiler from inspecting a file.
struct SDFFileCache {
  const SDFResourceLimits &limits;
  const slang::SourceManager &sources;
  llvm::StringMap<std::shared_ptr<const sdf::RecordFile>> files;
  uint64_t bytes = 0, entries = 0;

  SDFFileCache(const SDFResourceLimits &limits,
               const slang::SourceManager &sources)
      : limits(limits), sources(sources) {}
  std::shared_ptr<const sdf::RecordFile> read(const SDFCall &call);
};

struct SDFCalls {
  /// The calls at the start of the simulation in their order, then the others.
  std::vector<SDFCall> calls;
  /// The modules in the scope of a call.
  std::vector<const slang::ast::InstanceSymbol *> instances;
};

/// Finds and orders the calls in the elaborated design.
std::unique_ptr<SDFCalls>
findSDFCalls(slang::ast::Compilation &compilation,
             const slang::SourceManager &sourceManager,
             const SDFResourceLimits &limits);

} // namespace talos::frontend

#endif // TALOS_LIB_FRONTEND_SDF_H
