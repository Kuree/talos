//===- SDF.h - Static Standard Delay Format annotation --------*- C++ -*-===//
//
// Private frontend support for compiling statically named SDF files into the
// elaborated timing metadata imported into Talos IR.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_FRONTEND_SDF_H
#define TALOS_LIB_FRONTEND_SDF_H

#include "talos/Frontend/SDF.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/ArrayRef.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace slang {
class SourceManager;
namespace ast {
class CallExpression;
class Compilation;
class Expression;
class InstanceSymbol;
class SpecparamSymbol;
class Symbol;
class SystemTimingCheckSymbol;
class TimingPathSymbol;
} // namespace ast
} // namespace slang

namespace talos::frontend {

/// The condition `expression` of a path or timing check as SDF compares it
/// (sdf::PathCondition::sourceText).
std::string getSDFConditionText(const slang::ast::Symbol &scope,
                                const slang::ast::Expression &expression);

class SDFAnnotationDatabase {
public:
  using DelayVector = llvm::SmallVector<std::optional<int64_t>, 12>;

  struct DelayFields {
    llvm::SmallVector<std::optional<int64_t>, 3> delays;
    // Null means all corners use delays. A missing inactive bank means that
    // a present field could not be represented. Empty fields inside a bank
    // leave the corresponding preannotation timing value alone.
    struct InactiveBanks {
      std::array<std::optional<std::vector<std::optional<int64_t>>>, 2> banks;
      uint8_t sameAsActive = 0;
    };
    std::unique_ptr<InactiveBanks> inactive;
    std::optional<llvm::ArrayRef<std::optional<int64_t>>>
    fieldsForCorner(unsigned corner, unsigned active) const {
      if (!inactive || corner == active)
        return llvm::ArrayRef(delays);
      unsigned index = corner - unsigned(corner > active);
      if (inactive->sameAsActive & (1u << index))
        return llvm::ArrayRef(delays);
      const auto &bank = inactive->banks[index];
      if (!bank)
        return std::nullopt;
      return llvm::ArrayRef(*bank);
    }
  };

  struct DelayAnnotation : DelayFields {
    enum class Kind { Absolute, Increment } kind = Kind::Absolute;
    // An empty list matches every terminal of a multiple path (30.4.6).
    llvm::SmallVector<unsigned, 1> inputs, outputs;
    /// PATHPULSEPERCENT preserves exact decimal ratios until the current
    /// path delay is known. Each bank has the reject and error values.
    using PercentLimits = std::array<std::array<std::optional<std::string>, 2>, 3>;
    std::shared_ptr<const PercentLimits> percentLimits;
    // IOPATH entries with explicit pulse limits, including empty fields.
    uint16_t explicitPulseFields = 0;
    std::unique_ptr<std::array<DelayFields, 2>> limits;
    std::shared_ptr<const std::string> filename;
    uint64_t fileOrder = 0;
    unsigned line = 1;
    unsigned column = 1;
    /// The net or variable of the source port of an INTERCONNECT, or null for a
    /// delay from all sources (32.4.4).
    const slang::ast::Symbol *source = nullptr;

    bool precedes(const DelayAnnotation &other) const {
      return std::tie(fileOrder, line, column) <
             std::tie(other.fileOrder, other.line, other.column);
    }
  };
  using DelayAnnotations = llvm::SmallVector<DelayAnnotation, 2>;

  const DelayAnnotations *
  getTimingPathAnnotations(const slang::ast::TimingPathSymbol &path) const;
  /// IEEE 1800-2023 32.4.2: `delays` is indexed by timing-check argument
  /// position; an empty entry leaves that limit unchanged.
  const DelayAnnotations *getTimingCheckAnnotations(
      const slang::ast::SystemTimingCheckSymbol &check) const;
  /// IEEE 1800-2023 32.4.3: one value, in femtoseconds, per LABEL entry.
  const DelayAnnotations *
  getSpecparamAnnotations(const slang::ast::SpecparamSymbol &specparam) const;
  bool hasSpecparamAnnotations() const { return !specparamAnnotations.empty(); }
  /// IEEE 1800-2023 30.7.3: the banks hold the reject and error limits.
  const DelayAnnotations *
  getPathPulseAnnotations(const slang::ast::TimingPathSymbol &path) const;
  /// IEEE 1800-2023 32.4.4: the delays from the sources of an input port to its
  /// internal net or variable.
  const DelayAnnotations *
  getInterconnectAnnotations(const slang::ast::Symbol &portNet) const;
  bool isAppliedCall(const slang::ast::CallExpression &call) const;
  struct AnnotationLog {
    std::string path;
    std::string entries;
  };
  const AnnotationLog *getLog(const slang::ast::CallExpression &call) const;
  struct RuntimeCall {
    const slang::ast::InstanceSymbol *scope;
    unsigned corner;
    unsigned sourceCorner;
    std::string factor;
    std::optional<std::string> logPath;
    /// False if the file exists now and has no interconnect delay.
    bool interconnect;
  };
  const RuntimeCall *
  getRuntimeCall(const slang::ast::CallExpression &call) const;
  bool hasRuntimeCalls() const { return !runtimeCalls.empty(); }
  /// Whether an annotation during simulation can reach `instance`; with
  /// `interconnect` only one that can have interconnect delays.
  bool isAnnotatedLate(const slang::ast::InstanceSymbol &instance,
                       bool interconnect = false) const;

private:
  friend std::unique_ptr<SDFAnnotationDatabase>
  buildSDFAnnotationDatabase(slang::ast::Compilation &,
                             const slang::SourceManager &,
                             const SDFResourceLimits &, bool);

  llvm::DenseMap<const slang::ast::TimingPathSymbol *, DelayAnnotations>
      timingPathAnnotations;
  llvm::DenseMap<const slang::ast::SystemTimingCheckSymbol *, DelayAnnotations>
      timingCheckAnnotations;
  llvm::DenseMap<const slang::ast::SpecparamSymbol *, DelayAnnotations>
      specparamAnnotations;
  llvm::DenseMap<const slang::ast::TimingPathSymbol *, DelayAnnotations>
      pathPulseAnnotations;
  llvm::DenseMap<const slang::ast::Symbol *, DelayAnnotations>
      interconnectAnnotations;
  llvm::DenseSet<const slang::ast::CallExpression *> appliedCalls;
  llvm::DenseMap<const slang::ast::CallExpression *, RuntimeCall> runtimeCalls;
  llvm::DenseMap<const slang::ast::CallExpression *, AnnotationLog> logs;
};

/// Parse and resolve every statically supported `$sdf_annotate` call in the
/// elaborated design. Returns null after any fatal annotation diagnostic.
std::unique_ptr<SDFAnnotationDatabase>
buildSDFAnnotationDatabase(slang::ast::Compilation &compilation,
                           const slang::SourceManager &sourceManager,
                           const SDFResourceLimits &limits,
                           bool collectTimingCorners);

} // namespace talos::frontend

#endif // TALOS_LIB_FRONTEND_SDF_H
