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
  /// Null for a late call if the file is not known or can't be read now.
  std::shared_ptr<const sdf::RecordFile> file;
};

struct SDFCalls {
  /// The calls at the start of the simulation in their order, then the others.
  std::vector<SDFCall> calls;
  /// The modules in the scope of a call.
  std::vector<const slang::ast::InstanceSymbol *> instances;
};

/// Finds each `$sdf_annotate` call in the elaborated design and reads the files
/// of those at the start of the simulation. Returns null after an error.
std::unique_ptr<SDFCalls>
findSDFCalls(slang::ast::Compilation &compilation,
             const slang::SourceManager &sourceManager,
             const SDFResourceLimits &limits);

} // namespace talos::frontend

#endif // TALOS_LIB_FRONTEND_SDF_H
