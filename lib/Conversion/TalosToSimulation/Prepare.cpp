//===- Prepare.cpp - Freeze semantic IR into simulation units ===//
//
// Flattens design objects into numeric descriptors and creates isolated
// `simulation.func` shells with explicit captures. Shared declaration, type,
// and callable metadata is prepared before per-unit lowering runs in parallel.
//
//===----------------------------------------------------------------------===//

#include "Detail.h"
#include "LowerUnit.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareExpressions.h"
#include "PrepareLocals.h"
#include "PrepareNetTopology.h"
#include "PrepareRandomFunctions.h"
#include "PrepareRandomIteration.h"
#include "PrepareRandomTemplates.h"
#include "PrepareStatements.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "PrepareValidation.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/SAIF/SAIFOps.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Dialect/UPF/UPFOps.h"

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/Support/FormatVariadic.h"

#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMPREPAREPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

using namespace talos::simlowering;

static std::optional<uint64_t> getUnsigned64(IntegerAttr attribute) {
  if (!attribute || attribute.getValue().isNegative() ||
      attribute.getValue().getActiveBits() > 64)
    return std::nullopt;
  return attribute.getValue().getZExtValue();
}

using SparsePathBank = std::array<std::optional<int64_t>, 12>;
using PathBank = std::array<int64_t, 12>;

struct SDFPulsePercent {
  StringRef digits;
  unsigned fractionalDigits;
};

static std::optional<SDFPulsePercent> parseSDFPulsePercent(StringRef value) {
  auto [digits, exponent] = value.split('e');
  int order = 0;
  if (digits.empty() || digits.size() > 16384 ||
      exponent.getAsInteger(10, order) || order > 2 || order < -16402 ||
      (digits.size() > 1 && (digits.front() == '0' || digits.back() == '0')) ||
      !llvm::all_of(
          digits, [](char digit) { return digit >= '0' && digit <= '9'; }))
    return std::nullopt;
  int magnitude = static_cast<int>(digits.size()) + order;
  if (magnitude > 3 || (magnitude == 3 && digits != "1"))
    return std::nullopt;
  return SDFPulsePercent{digits, static_cast<unsigned>(2 - order)};
}

// Multiply in decimal by the target's integral tick count. Splitting the
// multiplicand by ten keeps the carry in sixty-four bits, even for INT64_MIN
// and long percentages. Retain the first discarded digit for rounding, as
// in the SDF delay parser. No allocation or wide integer division is needed.
static std::optional<int64_t> scaleSDFPulse(int64_t value, uint64_t precision,
                                            SDFPulsePercent percent) {
  uint64_t magnitude =
      value < 0 ? uint64_t{0} - uint64_t(value) : uint64_t(value);
  if (magnitude % precision)
    return std::nullopt;
  if (percent.digits == "0")
    return 0;
  if (percent.digits == "100" && percent.fractionalDigits == 2)
    return value;
  uint64_t ticks = magnitude / precision;
  if (percent.fractionalDigits > percent.digits.size() + 19)
    return 0;
  uint64_t result = 0, place = 1;
  unsigned position = 0, roundingDigit = 0;
  auto retainDigit = [&](unsigned digit) {
    if (position++ < percent.fractionalDigits) {
      roundingDigit = digit;
      return true;
    }
    if (digit && (!place || digit > (UINT64_MAX - result) / place))
      return false;
    result += digit * place;
    place = place <= UINT64_MAX / 10 ? place * 10 : 0;
    return true;
  };
  uint64_t carry = 0;
  for (char ch : llvm::reverse(percent.digits)) {
    unsigned digit = ch - '0';
    uint64_t low = carry % 10 + digit * (ticks % 10);
    carry = carry / 10 + digit * (ticks / 10) + low / 10;
    if (!retainDigit(low % 10))
      return std::nullopt;
  }
  while (carry) {
    if (!retainDigit(carry % 10))
      return std::nullopt;
    carry /= 10;
  }
  uint64_t limit = uint64_t(INT64_MAX) + unsigned(value < 0);
  if (position >= percent.fractionalDigits && roundingDigit >= 5) {
    if (result == UINT64_MAX)
      return std::nullopt;
    ++result;
  }
  if (result > limit / precision)
    return std::nullopt;
  uint64_t scaled = result * precision;
  if (scaled > uint64_t(INT64_MAX))
    return INT64_MIN;
  return value < 0 ? -static_cast<int64_t>(scaled)
                   : static_cast<int64_t>(scaled);
}

static SparsePathBank
expandSparsePathBank(ArrayRef<std::optional<int64_t>> values) {
  auto minimum = [](auto left, auto right) {
    return left && right ? std::min(left, right) : std::optional<int64_t>{};
  };
  auto maximum = [](auto left, auto right) {
    return left && right ? std::max(left, right) : std::optional<int64_t>{};
  };
  return timing::expandPathDelays(values.data(), values.size(), minimum,
                                  maximum);
}

static std::optional<SmallVector<std::optional<int64_t>, 12>>
readSDFPulseFields(ArrayAttr attr, bool increment) {
  if (!attr || !timing::isPathDelayCount(attr.size()))
    return std::nullopt;
  SmallVector<std::optional<int64_t>, 12> fields;
  for (Attribute value : attr) {
    if (isa<UnitAttr>(value)) {
      fields.push_back(std::nullopt);
      continue;
    }
    auto integer = dyn_cast<IntegerAttr>(value);
    if (!integer || !integer.getType().isSignlessInteger(64) ||
        (!increment && integer.getInt() < 0))
      return std::nullopt;
    fields.push_back(integer.getInt());
  }
  return fields;
}

struct ReplayedPathTiming {
  PathBank delays, reject, error;
};

struct AuthoredPulseSeed {
  std::optional<int64_t> reject;
  std::optional<int64_t> error;
};

static std::optional<ReplayedPathTiming>
replaySDFPulsePlan(ArrayAttr plan, uint64_t precision,
                   std::optional<AuthoredPulseSeed> sourcePulse,
                   uint64_t rejectPercent, uint64_t errorPercent) {
  if (!plan || plan.empty() || !precision || rejectPercent > 100 ||
      errorPercent > 100)
    return std::nullopt;
  auto source = readSDFPulseFields(dyn_cast<ArrayAttr>(plan[0]), false);
  if (!source)
    return std::nullopt;
  SparsePathBank delays = expandSparsePathBank(*source);
  SparsePathBank reject, error;
  uint16_t annotatedReject = 0, annotatedError = 0;
  const std::string rejectDigits = std::to_string(rejectPercent);
  const std::string errorDigits = std::to_string(errorPercent);
  SDFPulsePercent rejectRatio{rejectDigits, 2};
  SDFPulsePercent errorRatio{errorDigits, 2};
  auto scale = [&](std::optional<int64_t> delay, SDFPulsePercent ratio,
                   std::optional<int64_t> &limit) {
    if (delay) {
      limit = scaleSDFPulse(*delay, precision, ratio);
      return bool(limit);
    }
    limit = ratio.digits == "0" ? std::optional<int64_t>(0) : std::nullopt;
    return true;
  };
  if (sourcePulse) {
    reject.fill(sourcePulse->reject);
    error.fill(sourcePulse->error);
  } else {
    for (auto [delay, r, e] : llvm::zip_equal(delays, reject, error))
      if (!scale(delay, rejectRatio, r) || !scale(delay, errorRatio, e))
        return std::nullopt;
  }
  auto update = [](SparsePathBank &current,
                   ArrayRef<std::optional<int64_t>> raw, bool increment,
                   bool clamp, uint16_t *annotated = nullptr) {
    SparsePathBank fields = expandSparsePathBank(raw);
    for (unsigned index = 0; index != fields.size(); ++index) {
      auto &prior = current[index], &value = fields[index];
      if (!value)
        continue; // An empty SDF field preserves the current value.
      if (annotated)
        *annotated |= 1u << index;
      if (!increment) {
        prior = value;
      } else if (prior) {
        if (*value > 0 && *prior > INT64_MAX - *value)
          return false;
        if (*value < 0 && *value < -*prior) {
          if (!clamp)
            return false;
          prior = 0;
        } else {
          prior = *prior + *value;
        }
      }
    }
    return true;
  };
  for (Attribute attr : plan.getValue().drop_front()) {
    auto record = dyn_cast<DictionaryAttr>(attr);
    if (!record)
      return std::nullopt;
    if (auto values = record.getAs<ArrayAttr>("delay")) {
      bool increment = bool(record.getAs<UnitAttr>("increment"));
      auto fields = readSDFPulseFields(values, increment);
      auto explicitMask = record.getAs<IntegerAttr>("explicit");
      if (!fields ||
          record.size() != 1 + unsigned(increment) + (explicitMask ? 3u : 0u))
        return std::nullopt;
      unsigned mask = 0;
      SmallVector<std::optional<int64_t>, 12> r(fields->size()),
          e(fields->size());
      if (explicitMask) {
        auto explicitReject =
            readSDFPulseFields(record.getAs<ArrayAttr>("reject"), increment);
        auto explicitError =
            readSDFPulseFields(record.getAs<ArrayAttr>("error"), increment);
        if (!explicitMask.getType().isSignlessInteger(32) || !explicitReject ||
            !explicitError || explicitReject->size() != fields->size() ||
            explicitError->size() != fields->size() ||
            explicitMask.getUInt() == 0 ||
            explicitMask.getUInt() >= (1u << fields->size()))
          return std::nullopt;
        mask = explicitMask.getUInt();
        r = std::move(*explicitReject);
        e = std::move(*explicitError);
      }
      // Apply flat defaults and explicit overrides before the min/max
      // expansion in Table 32-4. Each declared transition has its own form.
      for (auto [index, field] : llvm::enumerate(*fields)) {
        if (mask & (1u << index))
          continue;
        r[index].reset();
        e[index].reset();
        if (field && (!scale(field, rejectRatio, r[index]) ||
                      !scale(field, errorRatio, e[index])))
          return std::nullopt;
      }
      if (!update(delays, *fields, increment, false) ||
          !update(reject, r, increment, true, &annotatedReject) ||
          !update(error, e, increment, true, &annotatedError))
        return std::nullopt;
    } else if (auto limits = record.getAs<ArrayAttr>("limits")) {
      auto fields = readSDFPulseFields(limits, false);
      if (!fields || fields->size() != 2 || record.size() != 1)
        return std::nullopt;
      if ((*fields)[0]) {
        reject.fill((*fields)[0]);
        annotatedReject = 0xfff;
      }
      if ((*fields)[1]) {
        error.fill((*fields)[1]);
        annotatedError = 0xfff;
      }
    } else if (auto limits = record.getAs<ArrayAttr>("percent")) {
      if (limits.size() != 2 || record.size() != 1)
        return std::nullopt;
      const std::array banks{&reject, &error};
      std::array flags{&annotatedReject, &annotatedError};
      for (auto [field, bank, annotated] :
           llvm::zip_equal(limits, banks, flags)) {
        if (isa<UnitAttr>(field))
          continue;
        auto string = dyn_cast<StringAttr>(field);
        auto ratio =
            string ? parseSDFPulsePercent(string.getValue()) : std::nullopt;
        if (!ratio)
          return std::nullopt;
        // PATHPULSEPERCENT is relative to the delay when it is applied.
        for (auto [delay, limit] : llvm::zip_equal(delays, *bank))
          if (!scale(delay, *ratio, limit))
            return std::nullopt;
        *annotated = 0xfff;
      }
    } else if (auto label = record.getAs<DenseI64ArrayAttr>("label")) {
      ArrayRef<int64_t> fields = label.asArrayRef();
      if (record.size() != 1 || fields.empty() || fields.front() <= 0 ||
          fields.front() >= (1 << 14))
        return std::nullopt;
      auto mask = static_cast<unsigned>(fields.front());
      size_t next = 1;
      for (unsigned index = 0; index != 14; ++index) {
        if (!(mask & (1u << index)))
          continue;
        if (next == fields.size() || fields[next] < -1)
          return std::nullopt;
        int64_t value = fields[next++];
        std::optional<int64_t> frozen =
            value < 0 ? std::nullopt : std::optional(value);
        if (index < delays.size()) {
          delays[index] = frozen;
          // A source default follows the reevaluated delay. Earlier
          // numeric SDF pulse annotations retain their values.
          if (!sourcePulse && ((!(annotatedReject & (1u << index)) &&
                                !scale(frozen, rejectRatio, reject[index])) ||
                               (!(annotatedError & (1u << index)) &&
                                !scale(frozen, errorRatio, error[index]))))
            return std::nullopt;
          continue;
        }
        if (!sourcePulse)
          return std::nullopt;
        auto &limits = index == delays.size() ? reject : error;
        uint16_t annotated =
            index == delays.size() ? annotatedReject : annotatedError;
        for (unsigned transition = 0; transition != limits.size(); ++transition)
          if (!(annotated & (1u << transition)))
            limits[transition] = frozen;
      }
      if (next != fields.size())
        return std::nullopt;
    } else {
      return std::nullopt;
    }
  }
  ReplayedPathTiming result;
  for (unsigned index = 0; index != delays.size(); ++index) {
    if (!delays[index] || !reject[index] || !error[index] ||
        *reject[index] < 0 || *error[index] < *reject[index])
      return std::nullopt;
    result.delays[index] = *delays[index];
    result.reject[index] = *reject[index];
    result.error[index] = *error[index];
  }
  return result;
}

static bool fitsPathArity(const PathBank &bank, size_t arity) {
  return arity == bank.size() ||
         timing::expandPathDelays(bank.data(), arity) == bank;
}

static bool fitsPathArity(const ReplayedPathTiming &bank, size_t arity) {
  return fitsPathArity(bank.delays, arity) &&
         fitsPathArity(bank.reject, arity) && fitsPathArity(bank.error, arity);
}

constexpr std::array<size_t, 5> pathArities{1, 2, 3, 6, 12};

static uint32_t getStableDPIID(StringRef cIdentifier) {
  uint64_t hash = talos_stable_hash(cIdentifier.data(), cIdentifier.size());
  uint32_t result = static_cast<uint32_t>(hash ^ (hash >> 32));
  return result == 0 ? 1 : result;
}

struct PreparedDPISignature {
  ArrayAttr entries;
  ArrayAttr aggregateLayouts;
  uint32_t logicalInputs;
};

static FailureOr<PreparedDPISignature>
prepareDPISignature(semantic::SVSubroutineSymbolOp subroutine,
                    Builder &builder) {
  MLIRContext *context = builder.getContext();
  SmallVector<Attribute> inputs;
  SmallVector<Attribute> copyOuts;
  SmallVector<Attribute> aggregateInputs;
  SmallVector<Attribute> aggregateCopyOuts;
  bool invalid = false;
  auto makeABI = [&](Type type, dpi::ArgumentDirection direction,
                     Location location) -> FailureOr<dpi::ABIAttr> {
    FailureOr<DPIABIType> classified = classifyDPIABIType(type, location);
    if (failed(classified))
      return failure();
    return dpi::ABIAttr::get(
        context, static_cast<dpi::ABIKind>(classified->kind), direction,
        classified->width, classified->fourState, classified->isSigned);
  };
  for (Operation *child : getChildren(subroutine)) {
    auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
    if (!formal)
      continue;
    std::optional<Type> semanticType = formal.getSemanticType();
    if (!semanticType) {
      formal.emitError("DPI formal has no semantic ABI type");
      invalid = true;
      continue;
    }
    dpi::ArgumentDirection direction =
        static_cast<dpi::ArgumentDirection>(formal.getDirection());
    FailureOr<dpi::ABIAttr> input =
        makeABI(*semanticType, direction, getSemanticLocation(formal));
    if (failed(input)) {
      invalid = true;
      continue;
    }
    Attribute aggregateLayout = builder.getUnitAttr();
    if (input->getKind() == dpi::ABIKind::UnpackedAggregate) {
      FailureOr<Type> normalized = getNormalizedSemanticType(formal);
      if (failed(normalized)) {
        invalid = true;
        continue;
      }
      FailureOr<dpi::AggregateABIAttr> layout = makeDPIAggregateABI(
          *semanticType, *normalized, getSemanticLocation(formal), builder);
      if (failed(layout)) {
        invalid = true;
        continue;
      }
      std::optional<uint64_t> span = sim::getProvenanceSpan(*normalized);
      if (!span || *span == 0 || *span > std::numeric_limits<uint32_t>::max()) {
        formal.emitError("DPI aggregate has no bounded transport layout");
        invalid = true;
        continue;
      }
      input = dpi::ABIAttr::get(context, input->getKind(), direction,
                                static_cast<uint32_t>(*span),
                                input->getFourState(), input->getIsSigned());
      aggregateLayout = *layout;
    }
    inputs.push_back(*input);
    aggregateInputs.push_back(aggregateLayout);
    if (direction != dpi::ArgumentDirection::Input)
      copyOuts.push_back(dpi::ABIAttr::get(
          context, input->getKind(), dpi::ArgumentDirection::Output,
          input->getWidth(), input->getFourState(), input->getIsSigned()));
    if (direction != dpi::ArgumentDirection::Input)
      aggregateCopyOuts.push_back(aggregateLayout);
  }
  SmallVector<Attribute> signature(inputs);
  SmallVector<Attribute> aggregateLayouts(aggregateInputs);
  if (subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Function) {
    auto semanticType = subroutine->getAttrOfType<TypeAttr>("semantic_type");
    auto subroutineType =
        semanticType
            ? dyn_cast<semantic::SubroutineType>(semanticType.getValue())
            : semantic::SubroutineType{};
    auto sourceSignature =
        subroutineType ? dyn_cast<FunctionType>(subroutineType.getSignature())
                       : FunctionType{};
    if (!sourceSignature || sourceSignature.getNumResults() != 1) {
      emitError(getSemanticLocation(subroutine))
          << "DPI function has no resolved result signature";
      invalid = true;
    } else if (!isa<semantic::VoidType>(sourceSignature.getResult(0))) {
      FailureOr<dpi::ABIAttr> result =
          makeABI(sourceSignature.getResult(0), dpi::ArgumentDirection::Result,
                  getSemanticLocation(subroutine));
      if (failed(result))
        invalid = true;
      else
        signature.push_back(*result);
      if (succeeded(result))
        aggregateLayouts.push_back(builder.getUnitAttr());
    }
  }
  if (invalid)
    return failure();
  llvm::append_range(signature, copyOuts);
  llvm::append_range(aggregateLayouts, aggregateCopyOuts);
  return PreparedDPISignature{builder.getArrayAttr(signature),
                              builder.getArrayAttr(aggregateLayouts),
                              static_cast<uint32_t>(inputs.size())};
}

/// The executable form of the frontend's declaration metadata of a
/// user-defined primitive, or null when it is malformed.
static sim::UdpAttr getUdpDeclaration(DictionaryAttr metadata) {
  auto name = metadata.getAs<StringAttr>("name");
  auto ports = metadata.getAs<ArrayAttr>("port_names");
  auto directions = metadata.getAs<DenseI64ArrayAttr>("port_directions");
  auto inputs = metadata.getAs<ArrayAttr>("table_inputs");
  auto states = metadata.getAs<DenseI64ArrayAttr>("table_states");
  auto outputs = metadata.getAs<DenseI64ArrayAttr>("table_outputs");
  auto edges = metadata.getAs<DenseI64ArrayAttr>("table_edges");
  auto sequential = metadata.getAs<BoolAttr>("is_sequential");
  auto edgeSensitive = metadata.getAs<BoolAttr>("is_edge_sensitive");
  if (!name || !ports || !directions || !inputs || !states || !outputs ||
      !edges || !sequential || !edgeSensitive ||
      static_cast<int64_t>(ports.size()) != directions.size() ||
      !llvm::all_of(ports, llvm::IsaPred<StringAttr>) ||
      static_cast<int64_t>(inputs.size()) != states.size() ||
      static_cast<int64_t>(inputs.size()) != outputs.size() ||
      static_cast<int64_t>(inputs.size()) != edges.size())
    return {};
  MLIRContext *context = metadata.getContext();
  // Table symbols are characters; a combinational row has no state.
  auto symbol = [&](int64_t value) {
    char character = static_cast<char>(value);
    return StringAttr::get(context,
                           value == 0 ? StringRef() : StringRef(&character, 1));
  };
  SmallVector<Attribute> rows;
  for (auto [row, state, output, edge] :
       llvm::zip(inputs, states.asArrayRef(), outputs.asArrayRef(),
                 edges.asArrayRef())) {
    auto text = dyn_cast<StringAttr>(row);
    if (!text || output == 0 || (edge != 0 && edge != 1))
      return {};
    rows.push_back(sim::UdpRowAttr::get(context, text, symbol(state),
                                        symbol(output), edge != 0));
  }
  return sim::UdpAttr::get(context, name, ports, directions,
                           sequential.getValue(), edgeSensitive.getValue(),
                           metadata.getAs<StringAttr>("init_value"),
                           ArrayAttr::get(context, rows));
}

static semantic::SVClassTypeOp getOwningClass(Operation *member) {
  for (Operation *parent = member ? member->getParentOp() : nullptr; parent;
       parent = parent->getParentOp())
    if (auto classType = dyn_cast<semantic::SVClassTypeOp>(parent))
      return classType;
  return {};
}

static Operation *getFirstChild(Operation *operation) {
  if (!operation || operation->getNumRegions() == 0 ||
      operation->getRegion(0).empty() ||
      operation->getRegion(0).front().empty())
    return nullptr;
  return &operation->getRegion(0).front().front();
}

/// Whether the grammar makes this expression operand a constant_expression
/// that lowering reads as a constant: a simple part-select bound (IEEE
/// 1800-2023 11.5.1), a replication count (11.4.12.1), or the count of a
/// replicated assignment pattern or an array pattern key (A.6.7.1).
static bool isConstantOperand(Operation *operand) {
  Operation *parent = operand->getParentOp();
  if (auto select = dyn_cast<semantic::SVRangeSelectExpressionOp>(parent))
    return select.getSelectionKind() ==
               semantic::SVRangeSelectionKind::Simple &&
           getFirstChild(parent) != operand;
  if (auto pattern =
          dyn_cast<semantic::SVStructuredAssignmentPatternExpressionOp>(
              parent)) {
    // Index setters follow the member and type setters as key/value pairs.
    uint64_t keys =
        pattern.getMemberSetterCount() + pattern.getTypeSetterCount();
    auto position = static_cast<uint64_t>(
        std::distance(operand->getBlock()->begin(), operand->getIterator()));
    return position >= keys && (position - keys) % 2 == 0 &&
           (position - keys) / 2 < pattern.getIndexSetterCount();
  }
  return isa<semantic::SVReplicationExpressionOp,
             semantic::SVReplicatedAssignmentPatternExpressionOp>(parent) &&
         getFirstChild(parent) == operand;
}

/// Slang flattens `vif.child.member` and `vif.child.method()` receivers to the
/// original virtual handle while retaining the nested selection in the exact
/// referenced symbol. Freeze that symbol ancestry for later unit isolation.
static void freezeVirtualInterfaceReceiverMembers(
    Operation *expression, Operation *receiver, SymbolRefAttr reference,
    const llvm::StringMap<Operation *> &semanticSymbols, Builder &builder) {
  if (!expression || !receiver || !reference ||
      sim::has<sim::metadata::VirtualInterfaceReceiverMembers>(expression))
    return;
  auto typeAttr = receiver->getAttrOfType<TypeAttr>("semantic_type");
  auto receiverType =
      typeAttr ? dyn_cast<semantic::VirtualInterfaceType>(typeAttr.getValue())
               : semantic::VirtualInterfaceType{};
  if (!receiverType)
    return;
  auto target = semanticSymbols.find(reference.getLeafReference());
  if (target == semanticSymbols.end())
    return;

  SmallVector<std::pair<StringAttr, SymbolRefAttr>> reversedMembers;
  bool foundReceiver = false;
  for (Operation *cursor = target->second->getParentOp(); cursor;
       cursor = cursor->getParentOp()) {
    if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(cursor)) {
      if (body->getAttrOfType<SymbolRefAttr>("virtual_interface_identity") ==
          receiverType.getInterfaceName()) {
        foundReceiver = true;
        break;
      }
      continue;
    }
    auto instance = dyn_cast<semantic::SVInstanceSymbolOp>(cursor);
    if (!instance)
      continue;
    semantic::SVInstanceBodySymbolOp body;
    for (Operation *child : getChildren(instance))
      if ((body = dyn_cast<semantic::SVInstanceBodySymbolOp>(child)))
        break;
    auto identity =
        body ? body->getAttrOfType<SymbolRefAttr>("virtual_interface_identity")
             : SymbolRefAttr{};
    if (identity)
      reversedMembers.push_back(
          {builder.getStringAttr(getDebugName(instance)), identity});
  }
  if (!foundReceiver || reversedMembers.empty())
    return;

  SmallVector<Attribute> members;
  members.reserve(reversedMembers.size());
  for (auto [member, identity] : llvm::reverse(reversedMembers))
    members.push_back(sim::VirtualInterfaceMemberAttr::get(builder.getContext(),
                                                           member, identity));
  sim::set<sim::metadata::VirtualInterfaceReceiverMembers>(
      expression, builder.getArrayAttr(members));
}

static bool containsResolutionOperation(Operation *root, Operation *nested) {
  for (Operation *current = nested; current; current = current->getParentOp())
    if (current == root)
      return true;
  return false;
}

static bool isResolutionStorageBase(Operation *lvalue, Operation *reference) {
  if (lvalue == reference)
    return isa<semantic::SVNamedValueExpressionOp,
               semantic::SVHierarchicalValueExpressionOp>(lvalue);
  SmallVector<Operation *> children = getChildren(lvalue);
  if (isa<semantic::SVMemberAccessExpressionOp,
          semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(lvalue))
    return !children.empty() &&
           containsResolutionOperation(children.front(), reference) &&
           isResolutionStorageBase(children.front(), reference);
  if (isa<semantic::SVConcatenationExpressionOp>(lvalue))
    return llvm::any_of(children, [&](Operation *child) {
      return containsResolutionOperation(child, reference) &&
             isResolutionStorageBase(child, reference);
    });
  return false;
}

static bool isWrittenResolutionReference(Operation *reference) {
  for (Operation *ancestor = reference->getParentOp(); ancestor;
       ancestor = ancestor->getParentOp()) {
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(ancestor)) {
      SmallVector<Operation *> children = getChildren(assignment);
      size_t destinationIndex = assignment.getHasTimingControl() ? 1u : 0u;
      return destinationIndex < children.size() &&
             containsResolutionOperation(children[destinationIndex],
                                         reference) &&
             isResolutionStorageBase(children[destinationIndex], reference);
    }
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(ancestor)) {
      using Unary = semantic::SVUnaryOperator;
      Unary kind = unary.getOperatorKind();
      if (kind != Unary::Preincrement && kind != Unary::Predecrement &&
          kind != Unary::Postincrement && kind != Unary::Postdecrement)
        continue;
      SmallVector<Operation *> children = getChildren(unary);
      return children.size() == 1 &&
             containsResolutionOperation(children.front(), reference) &&
             isResolutionStorageBase(children.front(), reference);
    }
  }
  return false;
}

static bool isStatefulResolutionSystemCall(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      // Random-number functions update the process RNG state.
      .Cases({"$random", "$urandom", "$urandom_range", "$srandom"}, true)
      .Cases({"$dist_uniform", "$dist_normal", "$dist_exponential"}, true)
      .Cases({"$dist_poisson", "$dist_chi_square", "$dist_t"}, true)
      .Case("$dist_erlang", true)
      // File operations either mutate a stream or produce external effects.
      .Cases({"$fopen", "$fclose", "$fflush", "$fgetc", "$fgets"}, true)
      .Cases({"$fread", "$fseek", "$rewind", "$ungetc", "$fscanf"}, true)
      .Cases({"$fwrite", "$fdisplay", "$fmonitor", "$fstrobe"}, true)
      .Case("$ferror", true)
      // These calls mutate simulator or design state independently of their
      // apparent expression result.
      .Cases({"$readmemb", "$readmemh", "$sreadmemb", "$sreadmemh",
              "$writememb", "$writememh", "$key", "$nokey"},
             true)
      .Cases({"$q_initialize", "$q_add", "$q_remove", "$q_full", "$q_exam"},
             true)
      .Cases({"$timeformat", "$system", "$stop", "$finish"}, true)
      .Cases({"$talos_matched_source", "$talos_matched_tick"}, true)
      .Cases({"$talos_free_random", "$talos_free_solve"}, true)
      .Cases({"$log", "$nolog", "$reset", "$reset_count", "$reset_value",
              "$input", "$scope", "$showscopes", "$showvars", "$list"},
             true)
      .Cases({"$dumpfile", "$dumpvars", "$dumpon", "$dumpoff"}, true)
      .Cases({"$dumpall", "$dumplimit", "$dumpflush"}, true)
      .Cases({"$display", "$write", "$monitor", "$strobe"}, true)
      .Cases({"$async$and$array", "$sync$and$array", "$async$and$plane",
              "$sync$and$plane"},
             true)
      .Cases({"$async$nand$array", "$sync$nand$array", "$async$nand$plane",
              "$sync$nand$plane"},
             true)
      .Cases({"$async$or$array", "$sync$or$array", "$async$or$plane",
              "$sync$or$plane"},
             true)
      .Cases({"$async$nor$array", "$sync$nor$array", "$async$nor$plane",
              "$sync$nor$plane"},
             true)
      .Cases({"$info", "$warning", "$error", "$fatal"}, true)
      .Default(false);
}

/// Constraint branches are evaluated eagerly while building the candidate
/// predicate. Keep that legal by admitting only expression nodes that are
/// intrinsically total and side-effect-free. Admitted constraint functions are
/// expanded before this predicate runs, while assignments remain outside the
/// expression boundary. Partial arithmetic is admitted here only so the
/// encoder can apply its operand-sensitive legality checks; shifts have total
/// lowering that cannot introduce poison during exhaustive search.
static bool isSupportedRandomConstraintExpression(Operation *op) {
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
    return sim::has<sim::metadata::RandomNativeFunction>(call) ||
           (call.getIsSystemCall() &&
            isRandomConstraintSystemFunction(call.getCalleeName()));
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(op)) {
    using Unary = semantic::SVUnaryOperator;
    switch (unary.getOperatorKind()) {
    case Unary::Plus:
    case Unary::Minus:
    case Unary::BitwiseNot:
    case Unary::BitwiseAnd:
    case Unary::BitwiseOr:
    case Unary::BitwiseXor:
    case Unary::BitwiseNand:
    case Unary::BitwiseNor:
    case Unary::BitwiseXnor:
    case Unary::LogicalNot:
      return true;
    case Unary::Preincrement:
    case Unary::Predecrement:
    case Unary::Postincrement:
    case Unary::Postdecrement:
      return false;
    }
    llvm_unreachable("unhandled SystemVerilog unary operator");
  }
  if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(op)) {
    using Binary = semantic::SVBinaryOperator;
    switch (binary.getOperatorKind()) {
    case Binary::Add:
    case Binary::Subtract:
    case Binary::Multiply:
    case Binary::BinaryAnd:
    case Binary::BinaryOr:
    case Binary::BinaryXor:
    case Binary::BinaryXnor:
    case Binary::Equality:
    case Binary::Inequality:
    case Binary::CaseEquality:
    case Binary::CaseInequality:
    case Binary::GreaterThanEqual:
    case Binary::GreaterThan:
    case Binary::LessThanEqual:
    case Binary::LessThan:
    case Binary::WildcardEquality:
    case Binary::WildcardInequality:
    case Binary::LogicalAnd:
    case Binary::LogicalOr:
    case Binary::LogicalImplication:
    case Binary::LogicalEquivalence:
    case Binary::Divide:
    case Binary::Mod:
    case Binary::LogicalShiftLeft:
    case Binary::LogicalShiftRight:
    case Binary::ArithmeticShiftLeft:
    case Binary::ArithmeticShiftRight:
    case Binary::Power:
      return true;
    }
    llvm_unreachable("unhandled SystemVerilog binary operator");
  }
  // A string literal is a packed integral value or is converted to a string
  // in a string context, including as an associative key
  // (6.16 and 7.8.2, lrm-2023.txt:6690–6695,10189–10194).
  return isa<
      semantic::SVNamedValueExpressionOp,
      semantic::SVHierarchicalValueExpressionOp, semantic::SVIntegerLiteralOp,
      semantic::SVRealLiteralOp, semantic::SVStringLiteralOp,
      semantic::SVNullLiteralOp, semantic::SVUnbasedUnsizedIntegerLiteralOp,
      semantic::SVUnboundedLiteralOp, semantic::SVConversionExpressionOp,
      semantic::SVConditionalExpressionOp, semantic::SVMinTypMaxExpressionOp,
      semantic::SVConcatenationExpressionOp,
      semantic::SVReplicationExpressionOp,
      semantic::SVElementSelectExpressionOp,
      semantic::SVRangeSelectExpressionOp, semantic::SVMemberAccessExpressionOp,
      semantic::SVSimpleAssignmentPatternExpressionOp,
      semantic::SVInsideExpressionOp, semantic::SVValueRangeExpressionOp,
      semantic::SVDistExpressionOp>(op);
}

/// Whether a fixed aggregate holds an event anywhere in its element
/// inventory. IEEE 1800-2017 6.17 gives every such element its own
/// synchronization object, which the root initializer materializes.
static bool typeContainsEvent(Type type) {
  if (isa<sim::EventType>(type))
    return true;
  // Every element of an array has the same type; a large memory array would
  // otherwise be inspected once per element.
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return typeContainsEvent(array.getElementType());
  if (!sim::isAggregateType(type))
    return false;
  unsigned count = sim::getAggregateNumElements(type);
  for (unsigned index = 0; index != count; ++index)
    if (typeContainsEvent(sim::getAggregateElementType(type, index)))
      return true;
  return false;
}

static bool
isProgramCodeUnit(Operation *op,
                  const llvm::StringMap<bool> &programDefinitionsByName,
                  llvm::DenseMap<Operation *, bool> &programInstances) {
  if (op->getParentOfType<semantic::SVAnonymousProgramSymbolOp>())
    return true;
  auto instance = op->getParentOfType<semantic::SVInstanceSymbolOp>();
  if (!instance)
    return false;
  auto [cached, inserted] = programInstances.try_emplace(instance, false);
  if (!inserted)
    return cached->second;
  auto reference = instance->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  if (!reference)
    return false;
  auto definition =
      SymbolTable::lookupNearestSymbolFrom<semantic::SVDefinitionSymbolOp>(
          instance, reference);
  if (definition)
    return cached->second = definition.getDefinitionKind() ==
                            semantic::SVDefinitionKind::Program;

  // Elaborated instance references use the frontend's stable symbol spelling,
  // which may be flat even when parsed as a nested SymbolRefAttr. Resolve the
  // source definition name as a deterministic fallback.
  auto referencedPath = instance->getAttrOfType<StringAttr>("referenced_path");
  return cached->second = referencedPath && programDefinitionsByName.lookup(
                                                referencedPath.getValue());
}

class TalosSimPreparePass
    : public impl::TalosSimPreparePassBase<TalosSimPreparePass> {
public:
  using Base = impl::TalosSimPreparePassBase<TalosSimPreparePass>;
  using Base::Base;

  void runOnOperation() override;
};

// IEEE 1800-2023 8.19: an instance constant may be assigned only once, in its
// class constructor. Count the assignments that can run along one constructor
// path: a sequence adds, if/case branches take the maximum, and an assignment
// in a loop body counts as two. A constructor with an early exit leaves the
// path structure undecided here, so it is not checked.
using ConstAssignmentCounts = llvm::StringMap<unsigned>;

static void checkConstructorConstAssignments(
    Operation *constructor, const llvm::StringSet<> &instanceConstants,
    bool &invalid) {
  bool undecided = false;
  // The last assignment to each constant in source order is the one that can
  // be the second.
  llvm::StringMap<Operation *> lastAssignment;
  auto assignedConstant = [&](Operation *assignment) -> StringRef {
    SmallVector<Operation *> children = getChildren(assignment);
    if (children.empty())
      return {};
    Operation *lvalue = children.front();
    if (auto access = dyn_cast<semantic::SVMemberAccessExpressionOp>(lvalue)) {
      // Only this.v names the object under construction.
      SmallVector<Operation *> base = getChildren(access);
      auto object = base.size() == 1 ? base.front() : nullptr;
      auto reference =
          object ? object->getAttrOfType<StringAttr>("referenced_path")
                 : StringAttr{};
      if (!reference || !reference.getValue().ends_with(".this"))
        return {};
    } else if (!isa<semantic::SVNamedValueExpressionOp>(lvalue)) {
      return {};
    }
    auto path = lvalue->getAttrOfType<StringAttr>("referenced_path");
    return path && instanceConstants.contains(path.getValue())
               ? path.getValue()
               : StringRef{};
  };
  auto add = [](ConstAssignmentCounts &into, const ConstAssignmentCounts &from,
                unsigned factor) {
    for (const auto &entry : from)
      into[entry.getKey()] += entry.getValue() * factor;
  };
  std::function<ConstAssignmentCounts(Operation *)> count =
      [&](Operation *op) -> ConstAssignmentCounts {
    ConstAssignmentCounts result;
    if (isa<semantic::SVReturnStatementOp, semantic::SVBreakStatementOp,
            semantic::SVContinueStatementOp, semantic::SVDisableStatementOp,
            semantic::SVDisableForkStatementOp>(op)) {
      undecided = true;
      return result;
    }
    SmallVector<Operation *> children = getChildren(op);
    if (isa<semantic::SVAssignmentExpressionOp>(op))
      if (StringRef constant = assignedConstant(op); !constant.empty()) {
        ++result[constant];
        lastAssignment[constant] = op;
      }
    if (auto conditional = dyn_cast<semantic::SVConditionalStatementOp>(op)) {
      // Conditions run before either branch; the branches exclude each other.
      size_t conditions = conditional.getConditionCount();
      ConstAssignmentCounts branches;
      for (auto [index, child] : llvm::enumerate(children)) {
        ConstAssignmentCounts inner = count(child);
        if (index < conditions) {
          add(result, inner, 1);
          continue;
        }
        for (const auto &entry : inner)
          branches[entry.getKey()] =
              std::max(branches[entry.getKey()], entry.getValue());
      }
      add(result, branches, 1);
      return result;
    }
    if (auto caseStatement = dyn_cast<semantic::SVCaseStatementOp>(op)) {
      auto layout = caseStatement.getLayout();
      if (!layout) {
        undecided = true;
        return result;
      }
      // The selector and labels run before any item body; the bodies exclude
      // each other.
      size_t firstBody = children.size() - layout->statements().size();
      ConstAssignmentCounts branches;
      for (auto [index, child] : llvm::enumerate(children)) {
        ConstAssignmentCounts inner = count(child);
        if (index < firstBody) {
          add(result, inner, 1);
          continue;
        }
        for (const auto &entry : inner)
          branches[entry.getKey()] =
              std::max(branches[entry.getKey()], entry.getValue());
      }
      add(result, branches, 1);
      return result;
    }
    bool loop = isa<semantic::SVForLoopStatementOp,
                    semantic::SVWhileLoopStatementOp,
                    semantic::SVDoWhileLoopStatementOp,
                    semantic::SVForeachLoopStatementOp,
                    semantic::SVRepeatLoopStatementOp,
                    semantic::SVForeverLoopStatementOp>(op);
    // Anything else, including a pattern or random case, a fork or a
    // conditional expression, either adds or cannot be decided structurally.
    if (isa<semantic::SVPatternCaseStatementOp, semantic::SVRandCaseStatementOp,
            semantic::SVRandSequenceStatementOp,
            semantic::SVConditionalExpressionOp>(op))
      undecided = true;
    for (Operation *child : children)
      add(result, count(child), 1);
    if (loop)
      for (auto &entry : result)
        entry.getValue() = std::min(2u, entry.getValue() * 2);
    return result;
  };
  ConstAssignmentCounts total = count(constructor);
  if (undecided)
    return;
  for (const auto &entry : total) {
    if (entry.getValue() < 2)
      continue;
    mlir::emitError(lastAssignment.lookup(entry.getKey())->getLoc())
        << "instance constant '" << entry.getKey()
        << "' can be assigned more than once in the constructor";
    invalid = true;
  }
}

static SmallVector<Operation *> getDriverDependencyRoots(Operation *unit) {
  SmallVector<Operation *> dependencyRoots;
  if (isa<semantic::SVContinuousAssignSymbolOp>(unit)) {
    SmallVector<Operation *> roots = getChildren(unit);
    auto assignment =
        roots.empty()
            ? semantic::SVAssignmentExpressionOp{}
            : dyn_cast<semantic::SVAssignmentExpressionOp>(roots.front());
    SmallVector<Operation *> children =
        assignment ? getChildren(assignment) : SmallVector<Operation *>{};
    if (children.size() == 2)
      dependencyRoots.push_back(children.back());
  } else if (isa<semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
    bool sawInput = false;
    for (Operation *root : getChildren(unit)) {
      if (isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(root))
        continue;
      sawInput |= !isa<semantic::SVAssignmentExpressionOp>(root);
      if (sawInput)
        dependencyRoots.push_back(root);
    }
  } else if (isa<semantic::SVNetSymbolOp>(unit)) {
    dependencyRoots = getNetInitializerExpressions(unit);
  }
  return dependencyRoots;
}

/// The work of talos-sim-prepare on one module: freezes its semantic design
/// into simulation units. The pass builds one and runs it.
class DesignPreparation {
public:
  DesignPreparation(ModuleOp module, const TalosSimPreparePassOptions &options)
      : module(module), optimizeInputNets(options.optimizeInputNets),
        pruneUnusedCoverage(options.pruneUnusedCoverage),
        preserveVPIMethodBindings(options.preserveVPIMethodBindings),
        preserveVPIBoxBindings(options.preserveVPIBoxBindings),
        enableVPITimingWrites(options.enableVPITimingWrites),
        preserveVPIFrames(options.preserveVPIFrames) {}
  // Some members refer to other members.
  DesignPreparation(const DesignPreparation &) = delete;
  DesignPreparation &operator=(const DesignPreparation &) = delete;

  void run();

  /// Whether run() found the design invalid or could not prepare it.
  bool hasFailed() const { return passFailed; }

private:
  /// Which rarely used features the design has.
  struct RareFeatures {
    bool checkers = false;
    bool proceduralCheckers = false;
    bool classes = false;
    bool timingChecks = false;
    bool triggered = false;
    bool matched = false;
    bool getpattern = false;
    bool stacktrace = false;
  };
  /// The compiler-owned cycle state of a static randc property.
  struct StaticRandCStatePaths {
    std::string key, position, domain;
  };
  struct NegativeTimingDelayedTerminalPlan {
    std::string sourcePath;
    DescriptorInfo source;
    uint64_t delayedStorage = UINT64_MAX;
    int64_t delayTicks = 0;
    std::string monitorSymbol;
  };
  struct TimingTerminal {
    std::string path;
    uint64_t rootWidth = 0;
    uint64_t low = 0;
    uint64_t width = 0;
    uint64_t lsb = 0;

    bool isWhole() const { return low == 0 && width == rootWidth; }
  };
  struct SimpleTimingPath {
    semantic::SVTimingPathSymbolOp declaration;
    SmallVector<TimingTerminal, 2> inputs;
    TimingTerminal output;
    bool full = false;
    int32_t polarity;
    bool edgeSensitive = false;
    int32_t edgeIdentifier = 0;
    int32_t edgePolarity = 0;
    SmallVector<int64_t, 12> delays;
    SmallVector<int64_t, 12> pulseRejectLimits;
    SmallVector<int64_t, 12> pulseErrorLimits;
    bool pulseOnDetect = false;
    bool pulseShowCancelled = false;
    Operation *condition = nullptr;
    bool ifnone = false;
  };
  struct CompatibleConcreteClass {
    semantic::SVClassTypeOp classType;
    unsigned depth;
  };

  /// Records that the pass fails. The pass reports it after run() returns.
  void signalPassFailure() { passFailed = true; }
  /// The field of an unpacked structure type with the given index, or null.
  Operation *getRandomStructureField(Type type, unsigned ordinal);
  /// Erases the partially built design and fails the pass. Any failure after
  /// the design exists leaves a partially built design behind, so every exit
  /// erases it rather than emitting half-lowered IR.
  void abort() {
    design.erase();
    signalPassFailure();
  }
  uint64_t getScopeId(Operation *operation) { return scopes.lookup(operation); }
  Operation *resolveDirectCallee(semantic::SVCallExpressionOp call) {
    return preparedUnits.resolveDirectCallee(call, semanticSymbols);
  }
  /// The classes from the root base class down to `leaf`, cached per class.
  LogicalResult
  collectClassHierarchy(semantic::SVClassTypeOp leaf,
                        SmallVectorImpl<semantic::SVClassTypeOp> &hierarchy,
                        StringRef purpose);
  /// The concrete classes compatible with `declaredClass`, cached per class.
  FailureOr<SmallVector<CompatibleConcreteClass>>
  getCompatibleConcreteClasses(semantic::SVClassTypeOp declaredClass,
                               StringRef purpose);

  ModuleOp module;
  const bool optimizeInputNets;
  const bool pruneUnusedCoverage;
  const bool preserveVPIMethodBindings;
  const bool preserveVPIBoxBindings;
  const bool enableVPITimingWrites;
  const bool preserveVPIFrames;
  bool passFailed = false;

  /// Assertion declaration bodies, kept out of the module.
  Block assertionMetadata;
  std::optional<simlowering::SemanticTypeIndex> semanticTypes;
  /// Makes semanticTypes the current type index while this object lives.
  std::optional<simlowering::ScopedSemanticTypeIndex> semanticTypeScope;
  MLIRContext *context = module.getContext();
  ValidatedSemanticDesign validated;
  semantic::SVRootSymbolOp semanticRoot;
  llvm::StringMap<Operation *> &semanticSymbols = validated.symbols;
  llvm::DenseMap<std::pair<Type, unsigned>, Operation *> randomStructureFields;
  bool indexedRandomStructureFields = false;
  RareFeatures rareFeatures;
  SmallVector<std::pair<Operation *, Operation *>> primitiveAuthoredDelays;
  unsigned matchedTrackers = 0;
  llvm::StringSet<> explicitDelayedSources;
  bool invalid = false;
  SmallVector<Operation *> sourceUnits;
  llvm::DenseMap<Type, semantic::SVEnumTypeOp> enumDeclarations;
  uint64_t designPrecisionFs = std::numeric_limits<uint64_t>::max();

  // The design shell and its declarations.
  sim::SimDesignOp design;
  OpBuilder builder = OpBuilder(context);
  PreparedClassDeclarations classes;
  SmallVector<semantic::SVClassTypeOp> &classSources = classes.sources;
  llvm::DenseMap<Operation *, StringAttr> &classSymbols = classes.symbols;
  llvm::DenseMap<Operation *, FlatSymbolRefAttr> &classFieldSymbols =
      classes.fieldSymbols;
  llvm::DenseMap<Operation *, FlatSymbolRefAttr> &randcKeyFieldSymbols =
      classes.randcKeyFieldSymbols;
  llvm::DenseMap<Operation *, FlatSymbolRefAttr> &randcPositionFieldSymbols =
      classes.randcPositionFieldSymbols;
  llvm::DenseMap<Operation *, FlatSymbolRefAttr> &randcDomainFieldSymbols =
      classes.randcDomainFieldSymbols;
  llvm::DenseMap<Operation *, FlatSymbolRefAttr> &classMethodSymbols =
      classes.methodSymbols;
  llvm::DenseMap<Operation *, FlatSymbolRefAttr> &implicitConstructorSymbols =
      classes.implicitConstructorSymbols;
  llvm::DenseMap<Operation *, uint64_t> &virtualMethodSlots =
      classes.virtualMethodSlots;
  llvm::DenseMap<Operation *, uint64_t> &virtualMethodSignatures =
      classes.virtualMethodSignatures;
  llvm::StringMap<semantic::SVClassTypeOp> &semanticClasses =
      classes.semanticClasses;
  PreparedScopeDeclarations scopes;
  PreparedPortAliases portAliases;
  PreparedScopedDeclarations scopedDeclarations;
  PreparedConcurrentAssertions assertions;
  llvm::DenseMap<Operation *, FlatSymbolRefAttr> primitiveTerminals;
  llvm::StringMap<DescriptorInfo> descriptors;
  llvm::DenseMap<Operation *, StaticRandCStatePaths> staticRandCStatePaths;
  uint64_t nextStorageId = 0;
  llvm::DenseMap<Operation *, uint64_t> sampleDefaultSnapshots;
  SmallVector<semantic::SVCallExpressionOp> runtimeSDFCalls;
  SmallVector<NegativeTimingDelayedTerminalPlan> negativeTimingTerminals;

  // Timing.
  bool negativeChecksEnabled = false;
  ContinuousDriverMap continuousDrivers;
  llvm::StringMap<SmallVector<SimpleTimingPath, 2>> simpleTimingPaths;
  llvm::DenseSet<Operation *> solvedNegativeCorners;

  // Driver actors and SDF delay cells.
  llvm::DenseMap<Operation *, SmallVector<Attribute>> frozenTimingRules;
  llvm::DenseSet<Operation *> mergedPathDrivers;
  llvm::DenseMap<Operation *, DenseI64ArrayAttr> sdfDelayCells;
  llvm::DenseMap<Operation *,
                 SmallVector<std::pair<std::string, DescriptorInfo>, 3>>
      sdfDelayCaptures;
  llvm::DenseMap<Operation *, SmallVector<Attribute>> sdfCallTargets;

  // Static initialization and the code-unit inventory.
  llvm::DenseMap<Operation *, StringAttr> staticLiteralNets;
  PreparedUnits preparedUnits;
  SmallVector<PreparedUnit> &units = preparedUnits.units;
  llvm::DenseMap<Operation *, std::string> &directCalleeNames =
      preparedUnits.directCalleeNames;
  llvm::DenseMap<Operation *, sim::SimCodeUnitDeclOp> &codeUnitDeclarations =
      preparedUnits.declarations;
  uint64_t rootCodeUnitID = 0;
  sim::SimFuncOp rootInitializer;
  llvm::DenseMap<Operation *, SmallVector<semantic::SVClassTypeOp>>
      classHierarchyCache;
  llvm::DenseMap<Operation *, SmallVector<CompatibleConcreteClass>>
      compatibleConcreteClassCache;
};

Operation *DesignPreparation::getRandomStructureField(Type type,
                                                      unsigned ordinal) {
  if (!indexedRandomStructureFields) {
    // Index declarations once, lazily: scalar and array-only designs do not
    // need field references for reconstructed qualified structure actuals.
    semanticRoot->walk([&](semantic::SVFieldSymbolOp field) {
      auto owner =
          dyn_cast<semantic::SVUnpackedStructTypeOp>(field->getParentOp());
      auto index = field->getAttrOfType<IntegerAttr>("field_index");
      if (owner && index && !index.getValue().isNegative() &&
          index.getValue().getActiveBits() <= 32)
        randomStructureFields.try_emplace(
            std::make_pair(owner.getSemanticType(),
                           static_cast<unsigned>(index.getInt())),
            field);
    });
    indexedRandomStructureFields = true;
  }
  return randomStructureFields.lookup({type, ordinal});
}

LogicalResult DesignPreparation::collectClassHierarchy(
    semantic::SVClassTypeOp leaf,
    SmallVectorImpl<semantic::SVClassTypeOp> &hierarchy, StringRef purpose) {
  llvm::SmallPtrSet<Operation *, 8> visiting;
  std::function<LogicalResult(semantic::SVClassTypeOp,
                              SmallVectorImpl<semantic::SVClassTypeOp> &)>
      collect = [&](semantic::SVClassTypeOp classType,
                    SmallVectorImpl<semantic::SVClassTypeOp> &result)
      -> LogicalResult {
    auto cached = classHierarchyCache.find(classType);
    if (cached != classHierarchyCache.end()) {
      llvm::append_range(result, cached->second);
      return success();
    }
    if (!visiting.insert(classType).second)
      return classType.emitError("randomization class hierarchy is cyclic");
    SmallVector<semantic::SVClassTypeOp> resolved;
    if (std::optional<Type> baseType = classType.getBaseClass()) {
      auto baseHandle = dyn_cast<semantic::ClassHandleType>(*baseType);
      auto base = baseHandle ? semanticClasses.find(
                                   baseHandle.getClassName().getLeafReference())
                             : semanticClasses.end();
      if (base == semanticClasses.end()) {
        emitError(getSemanticLocation(classType))
            << purpose << " cannot resolve the base class";
        return failure();
      }
      if (failed(collect(base->second, resolved)))
        return failure();
    }
    resolved.push_back(classType);
    visiting.erase(classType);
    auto [entry, inserted] =
        classHierarchyCache.try_emplace(classType, std::move(resolved));
    (void)inserted;
    llvm::append_range(result, entry->second);
    return success();
  };
  return collect(leaf, hierarchy);
}

auto DesignPreparation::getCompatibleConcreteClasses(
    semantic::SVClassTypeOp declaredClass, StringRef purpose)
    -> FailureOr<SmallVector<CompatibleConcreteClass>> {
  auto cached = compatibleConcreteClassCache.find(declaredClass);
  if (cached != compatibleConcreteClassCache.end())
    return cached->second;
  SmallVector<CompatibleConcreteClass> compatibleClasses;
  StringRef targetInterface;
  if (declaredClass.getIsInterface())
    targetInterface =
        cast<semantic::ClassHandleType>(declaredClass.getSemanticType())
            .getClassName()
            .getLeafReference();
  for (semantic::SVClassTypeOp candidate : classSources) {
    if (candidate.getIsAbstract() || candidate.getIsInterface())
      continue;
    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(candidate, hierarchy, purpose)))
      return failure();
    bool compatible = llvm::is_contained(hierarchy, declaredClass);
    if (!compatible && !targetInterface.empty())
      for (semantic::SVClassTypeOp hierarchyClass : hierarchy) {
        for (Attribute attribute : hierarchyClass.getImplementedInterfaces()) {
          auto type = dyn_cast<TypeAttr>(attribute);
          auto interface =
              type ? dyn_cast<semantic::ClassHandleType>(type.getValue())
                   : semantic::ClassHandleType{};
          if (interface &&
              interface.getClassName().getLeafReference() == targetInterface) {
            compatible = true;
            break;
          }
        }
        if (compatible)
          break;
      }
    if (compatible)
      compatibleClasses.push_back(
          {candidate, static_cast<unsigned>(hierarchy.size())});
  }
  compatibleConcreteClassCache.try_emplace(declaredClass, compatibleClasses);
  return compatibleClasses;
}

void DesignPreparation::run() {
  // Assertion declaration bodies supply reflection of the written syntax.
  // Keep them outside process, event monitor, and capture inventories.
  for (auto body :
       llvm::make_early_inc_range(module.getOps<semantic::SVAssertionBodyOp>()))
    body->moveBefore(&assertionMetadata, assertionMetadata.end());
  // IEEE 1800-2023 27.5 and 37.85. Slang conversion already drops inactive
  // arms. Normalize direct Talos input before indexing any source identities.
  module.walk<WalkOrder::PreOrder>([](semantic::SVGenerateBlockSymbolOp block) {
    if (auto inactive = block->getAttrOfType<BoolAttr>("is_uninstantiated");
        inactive && inactive.getValue()) {
      // An indexed generate-array member is malformed if marked inactive.
      // Preserve it for the topology verifier to diagnose the bad index map.
      auto array = dyn_cast_if_present<semantic::SVGenerateBlockArraySymbolOp>(
          block->getParentOp());
      if (!array || !array.getArrayIndicesAttr())
        block.erase();
      return WalkResult::skip();
    }
    return WalkResult::advance();
  });
  if (failed(normalizeDefaultedConstructors(module)) ||
      failed(rewriteBuiltinBaseClasses(module))) {
    signalPassFailure();
    return;
  }
  semanticTypes.emplace(module);
  semanticTypeScope.emplace(*semanticTypes);
  if (failed(expandModportExpressions(module))) {
    signalPassFailure();
    return;
  }

  bool usesFunctionalCoverageDatabase = false;
  module.walk([&](semantic::SVCallExpressionOp call) {
    if (!call.getIsSystemCall())
      return;
    usesFunctionalCoverageDatabase |=
        llvm::StringSwitch<bool>(call.getCalleeName())
            .Cases(
                {"$get_coverage", "$set_coverage_db_name", "$load_coverage_db"},
                true)
            .Default(false);
  });
  if (usesFunctionalCoverageDatabase) {
    SmallVector<Attribute> metrics;
    if (auto current = cov::get<cov::Metrics>(module))
      llvm::append_range(metrics, current);
    bool hasFunctional = llvm::any_of(metrics, [](Attribute attribute) {
      auto metric = dyn_cast<StringAttr>(attribute);
      return metric && metric.getValue() == "functional";
    });
    if (!hasFunctional) {
      metrics.push_back(StringAttr::get(context, "functional"));
      cov::set<cov::Metrics>(module, ArrayAttr::get(context, metrics));
    }
  }

  bool pruneCoverage = pruneUnusedCoverage;
  if (auto metrics = cov::get<cov::Metrics>(module))
    pruneCoverage &= !llvm::any_of(metrics, [](Attribute attribute) {
      auto metric = dyn_cast<StringAttr>(attribute);
      return metric && metric.getValue() == "functional";
    });

  FailureOr<ValidatedSemanticDesign> validation =
      validateSemanticDesign(module, pruneCoverage);
  if (failed(validation)) {
    signalPassFailure();
    return;
  }
  validated = std::move(*validation);
  semanticRoot = validated.root;
  OpBuilder coveragePlanBuilder(context);
  if (failed(materializeInheritedCovergroupPlans(semanticRoot,
                                                 coveragePlanBuilder)) ||
      failed(materializeCovergroupTypeOptionInitializers(
          semanticRoot, coveragePlanBuilder,
          validated.unusedEmbeddedCovergroupTypes))) {
    signalPassFailure();
    return;
  }
  // One walk decides which rarely used features are present, so that a design
  // without them does not pay a walk for each.
  semanticRoot->walk([&](Operation *op) {
    if (op->hasAttr("vpi_primitive_authored_delay"))
      primitiveAuthoredDelays.emplace_back(op->getParentOp(), op);
    if (isa<semantic::SVCheckerInstanceBodySymbolOp>(op)) {
      rareFeatures.checkers = true;
    } else if (isa<semantic::SVProceduralCheckerStatementOp>(op)) {
      rareFeatures.proceduralCheckers = true;
    } else if (isa<semantic::SVClassPropertySymbolOp>(op)) {
      rareFeatures.classes = true;
    } else if (isa<semantic::SVSystemTimingCheckSymbolOp>(op)) {
      rareFeatures.timingChecks = true;
    } else if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op)) {
      StringRef name = call.getCalleeName();
      rareFeatures.triggered |= name == "triggered";
      rareFeatures.matched |= name == "matched";
      rareFeatures.getpattern |= name == "$getpattern";
      rareFeatures.stacktrace |= name == "$stacktrace";
    }
  });
  // This inventory is source-only. Keep it out of primitive terminal
  // discovery, capture analysis and actor bodies.
  std::unique_ptr<Block> delayExpressions;
  if (!primitiveAuthoredDelays.empty()) {
    delayExpressions = std::make_unique<Block>();
    llvm::SmallPtrSet<Operation *, 8> owners;
    for (auto [owner, delay] : primitiveAuthoredDelays) {
      if (!isa_and_nonnull<semantic::SVPrimitiveInstanceSymbolOp,
                           semantic::SVInstanceArraySymbolOp>(owner) ||
          !isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(
              delay) ||
          !owners.insert(owner).second) {
        delay->emitOpError("requires one exact primitive delay owner");
        signalPassFailure();
        return;
      }
      delay->remove();
      delayExpressions->push_back(delay);
    }
  }
  if (rareFeatures.proceduralCheckers)
    bindProceduralCheckerClocks(semanticRoot, coveragePlanBuilder);
  if (rareFeatures.triggered)
    rewriteTriggeredLocalOutputs(semanticRoot, coveragePlanBuilder);
  if (failed(resolveInferredAssertionQueries(semanticRoot, coveragePlanBuilder)) ||
      failed(rebindVirtualInterfaceCallDefaults(semanticRoot, semanticSymbols,
                                                coveragePlanBuilder))) {
    signalPassFailure();
    return;
  }
  if (rareFeatures.checkers && failed(synthesizeCheckerOutputs(
                                   semanticRoot, semanticSymbols,
                                   coveragePlanBuilder))) {
    signalPassFailure();
    return;
  }
  if (rareFeatures.checkers && failed(synthesizeFreeCheckerVariables(
                                   semanticRoot, coveragePlanBuilder))) {
    signalPassFailure();
    return;
  }
  if (rareFeatures.proceduralCheckers)
    synthesizeProceduralCheckers(semanticRoot, semanticSymbols,
                                 coveragePlanBuilder);
  if (rareFeatures.matched &&
      failed(synthesizeMatchedTrackers(semanticRoot, coveragePlanBuilder,
                                       matchedTrackers))) {
    signalPassFailure();
    return;
  }
  if (rareFeatures.timingChecks &&
      !sim::has<sim::metadata::NoNegativeTimingChecks>(module) &&
      failed(synthesizeExplicitDelayedDrivers(semanticRoot, coveragePlanBuilder,
                                              explicitDelayedSources))) {
    signalPassFailure();
    return;
  }

  // IEEE 1800-2023 8.19: an instance constant takes its value once, in the
  // class constructor.
  if (rareFeatures.classes) {
    llvm::StringSet<> instanceConstants;
    semanticRoot->walk([&](semantic::SVClassPropertySymbolOp property) {
      if (property.getIsConst().value_or(false) &&
          property.getLifetime() != semantic::SVVariableLifetime::Static &&
          getChildren(property).empty())
        instanceConstants.insert(getHierarchyName(property));
    });
    if (!instanceConstants.empty())
      semanticRoot->walk([&](semantic::SVSubroutineSymbolOp subroutine) {
        if (subroutine.getIsConstructor().value_or(false))
          checkConstructorConstAssignments(subroutine, instanceConstants,
                                           invalid);
      });
  }

  // IEEE 1800-2023 D.3: $getpattern "may only be used in a continuous
  // assignment statement where the left-hand side is a concatenation of scalar
  // nets and the argument to the system function is a memory element
  // reference."
  if (rareFeatures.getpattern)
    semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
      if (!call.getIsSystemCall() || call.getCalleeName() != "$getpattern")
        return;
      Operation *use = call->getParentOp();
      while (isa_and_nonnull<semantic::SVConversionExpressionOp>(use))
        use = use->getParentOp();
      auto assignment =
          dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(use);
      SmallVector<Operation *> operands =
          assignment ? getChildren(assignment) : SmallVector<Operation *>{};
      auto target = operands.empty()
                        ? semantic::SVConcatenationExpressionOp{}
                        : dyn_cast<semantic::SVConcatenationExpressionOp>(
                              operands.front());
      bool placed =
          target && isa_and_nonnull<semantic::SVContinuousAssignSymbolOp>(
                        assignment->getParentOp());
      auto isScalarNet = [&](Operation *operand) {
        auto reference =
            operand->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto type = operand->getAttrOfType<TypeAttr>("semantic_type");
        auto symbol = reference
                          ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
        return symbol != semanticSymbols.end() &&
               isa<semantic::SVNetSymbolOp>(symbol->second) && type &&
               getSemanticPackedWidth(type.getValue()) == 1;
      };
      placed = placed && llvm::all_of(getChildren(target), isScalarNet);
      SmallVector<Operation *> arguments = getChildren(call);
      auto element = arguments.size() == 1
                         ? dyn_cast<semantic::SVElementSelectExpressionOp>(
                               arguments.front())
                         : semantic::SVElementSelectExpressionOp{};
      SmallVector<Operation *> selected =
          element ? getChildren(element) : SmallVector<Operation *>{};
      auto arrayType =
          selected.empty()
              ? TypeAttr{}
              : selected.front()->getAttrOfType<TypeAttr>("semantic_type");
      // A select of a packed vector names a bit, not a memory element.
      if (!placed || !arrayType ||
          getSemanticPackedWidth(arrayType.getValue())) {
        emitError(getSemanticLocation(call))
            << "$getpattern may only be used in a continuous assignment to a "
               "concatenation of scalar nets with a memory element as its "
               "argument";
        invalid = true;
      }
    });

  // IEEE 1800-2023 20.17.2: $stacktrace reports the call stack from its
  // caller up to the top-level process. Generated code keeps no activation
  // records, so record the frames only where one chain of call sites is known
  // at compile time: each subroutine on it has exactly one static call site.
  // A subroutine with several callers, a class method (dispatch is dynamic)
  // or a recursive chain ends the list at the last unambiguous frame.
  if (rareFeatures.stacktrace) {
    SmallVector<Operation *> stacktraces;
    llvm::StringMap<SmallVector<Operation *>> callSites;
    semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
      auto name = call->getAttrOfType<StringAttr>("callee_name");
      auto system = call->getAttrOfType<BoolAttr>("is_system_call");
      if (system && system.getValue()) {
        if (name && name.getValue() == "$stacktrace")
          stacktraces.push_back(call);
        return;
      }
      if (auto path = call->getAttrOfType<StringAttr>("referenced_path"))
        callSites[path.getValue()].push_back(call);
    });
    auto enclosingSubroutine = [](Operation *op) {
      return op->getParentOfType<semantic::SVSubroutineSymbolOp>();
    };
    auto scopeName = [](Operation *op) -> StringRef {
      for (; op; op = op->getParentOp())
        if (op->hasAttrOfType<StringAttr>("hierarchical_name"))
          return getDisplayHierarchyName(op);
      return "$root";
    };
    auto describe = [&](Operation *op) {
      std::string text = scopeName(op).str();
      if (auto file = dyn_cast<FileLineColLoc>(getSemanticLocation(op)))
        text += (Twine(" at ") + file.getFilename().getValue() + ":" +
                 Twine(file.getLine()))
                    .str();
      return text;
    };
    for (Operation *stacktrace : stacktraces) {
      SmallVector<Attribute> frames;
      llvm::StringSet<> visited;
      semantic::SVSubroutineSymbolOp current = enclosingSubroutine(stacktrace);
      while (current && !current->getParentOfType<semantic::SVClassTypeOp>() &&
             visited.insert(getHierarchyName(current)).second) {
        auto sites = callSites.find(getHierarchyName(current));
        if (sites == callSites.end() || sites->second.size() != 1)
          break;
        Operation *site = sites->second.front();
        frames.push_back(StringAttr::get(context, describe(site)));
        current = enclosingSubroutine(site);
      }
      if (!frames.empty())
        stacktrace->setAttr("talos.stacktrace_frames",
                            ArrayAttr::get(context, frames));
    }
  }

  // Propagate stale frontend folds through expression parents in postorder.
  // Each expression enters this set at most once, avoiding a repeated upward
  // walk (and quadratic behavior) when one expression contains many affected
  // literals or compile-time queries.
  llvm::SmallPtrSet<Operation *, 16> staleFoldExpressions;
  // Expressions whose fold is withdrawn only because they contain a user
  // function call. Their frontend value is still the elaboration value.
  llvm::SmallPtrSet<Operation *, 16> callFoldExpressions;
  auto isSemanticExpression = [](Operation *operation) {
    return operation && operation->getName().getStringRef().starts_with(
                            "talos.sv.expression.");
  };

  // Freeze call-specific frontend facts while the whole elaborated inventory
  // is still available. This walk already visits every operation for
  // `$dumpports`, so repairing an affected expression chain below adds no
  // additional whole-design traversal.
  semanticRoot->walk<WalkOrder::PostOrder>([&](Operation *operation) {
    bool staleFold = staleFoldExpressions.erase(operation);
    bool callFold = callFoldExpressions.erase(operation);

    // IEEE 1800-2017 5.7.1: "Unsized unsigned literal constants where the
    // high-order bit is unknown (X or x) or three-state (Z or z) shall be
    // extended to the size of the expression containing the literal
    // constant." Slang widens such a literal with the zero padding of an
    // ordinary conversion, so its cached value -- and every fold computed
    // from it -- describes the wrong operand. Lowering fills the unknown bit
    // instead, so hand these expressions to it.
    if (std::optional<unsigned> filled =
            getUnsizedUnknownFillWidth(operation)) {
      Operation *widened = operation->getParentOp();
      auto widenedType = widened
                             ? widened->getAttrOfType<TypeAttr>("semantic_type")
                             : TypeAttr{};
      std::optional<uint64_t> widenedWidth =
          widenedType ? getSemanticPackedWidth(widenedType.getValue())
                      : std::nullopt;
      if (widenedWidth && *widenedWidth > *filled &&
          isSemanticExpression(widened))
        staleFoldExpressions.insert(widened);
    }

    // IEEE 1800-2023 32.4.3: an SDF-annotated specparam changes the value of
    // every expression that contains it, so its frontend fold and those of its
    // ancestors are stale.
    if (operation->hasAttr("sdf_annotated_specparam"))
      staleFold = true;

    auto call = dyn_cast<semantic::SVCallExpressionOp>(operation);

    // IEEE 1800-2017 13.4.2 gives locals in an ordinary static function
    // persistent simulation state, while 13.4.3 initializes them afresh for
    // each elaboration-time constant-function invocation. Slang can therefore
    // cache a valid elaboration value on a call that has different run-time
    // behavior. Preserve the call's cached value for consumers that explicitly
    // require a constant operand (for example, a part-select width), but never
    // let it fold an executable expression containing the call. A direct call
    // condition has no expression parent, so invalidate the call itself there.
    if (call && !call.getIsSystemCall()) {
      Operation *parent = operation->getParentOp();
      if (isSemanticExpression(parent))
        callFoldExpressions.insert(parent);
      else
        staleFold = true;
    }

    // IEEE 1800-2017 20.7 expands intermediate typedefs before numbering
    // dimensions. Slang's cached value currently uses the flattened storage
    // order, and enclosing expressions can therefore carry stale folds too.
    // Keep all unaffected frontend folds, but recompute this short expression
    // chain from the corrected compile-time query constants.
    if (call && call->hasAttr(arrayQueryDimensionsAttrName))
      staleFold = true;

    if ((staleFold || callFold) && isSemanticExpression(operation)) {
      // IEEE 1800-2017 13.4.3 evaluates a constant function call in a
      // constant expression at elaboration, with fresh locals, so a constant
      // operand withdrawn only for a call keeps its value for that use.
      if (!staleFold && isConstantOperand(operation))
        if (auto folded =
                operation->getAttrOfType<StringAttr>(foldedConstantAttrName))
          operation->setAttr(elaboratedConstantAttrName, folded);
      operation->removeAttr(foldedConstantAttrName);
      Operation *parent = operation->getParentOp();
      if (isSemanticExpression(parent))
        (staleFold ? staleFoldExpressions : callFoldExpressions).insert(parent);
    }

    if (!call)
      return;

    // `$dumpports` selections are arbitrary-symbol expressions whose semantic
    // type is void, so their module-instance kind is otherwise lost when code
    // units are isolated from the semantic symbol table.
    if (!call.getIsSystemCall() || call.getCalleeName() != "$dumpports")
      return;
    for (Operation *child : getChildren(call)) {
      auto selection = dyn_cast<semantic::SVArbitrarySymbolExpressionOp>(child);
      if (!selection)
        continue;
      auto found = semanticSymbols.find(
          selection.getReferencedSymbol().getLeafReference());
      Operation *target =
          found == semanticSymbols.end() ? nullptr : found->second;
      semantic::SVDefinitionSymbolOp definition;
      if (auto instance =
              dyn_cast_or_null<semantic::SVInstanceSymbolOp>(target)) {
        if (auto reference = instance.getReferencedSymbolAttr()) {
          auto source = semanticSymbols.find(reference.getLeafReference());
          if (source != semanticSymbols.end())
            definition =
                dyn_cast<semantic::SVDefinitionSymbolOp>(source->second);
        }
      }
      if (definition &&
          definition.getDefinitionKind() == semantic::SVDefinitionKind::Module)
        sim::mark<sim::metadata::DumpportsScope>(selection);
    }
  });

  // A sequence used as a procedural event is a static assertion instance
  // (IEEE 1800-2023 9.4.2.4). Mark the referenced declaration so preparation
  // can materialize one time-zero endpoint monitor and one shared event
  // descriptor. An instance with actual arguments is its own assertion
  // instance: it gets a private declaration whose body is the instance's
  // substituted body. An `iff` qualifies only the waiter. The bounded monitor
  // has no local-variable execution ABI, so local variables are rejected
  // instead of starting an inexact process-local monitor.
  SmallVector<semantic::SVAssertionInstanceExpressionOp> sequenceEvents;
  auto collectSequenceEvent = [&](Operation *expression) {
    auto instance =
        dyn_cast_or_null<semantic::SVAssertionInstanceExpressionOp>(expression);
    auto type = instance ? instance->getAttrOfType<TypeAttr>("semantic_type")
                         : TypeAttr{};
    if (type && isa<semantic::SequenceType>(type.getValue()))
      sequenceEvents.push_back(instance);
  };
  semanticRoot->walk([&](Operation *operation) {
    SmallVector<Operation *> children = getChildren(operation);
    if (children.empty())
      return;
    // 16.13.6: `.triggered` observes the same endpoint as an event control.
    auto call = dyn_cast<semantic::SVCallExpressionOp>(operation);
    if (isa<semantic::SVSignalEventControlOp>(operation) ||
        (call && call.getCalleeName() == "triggered"))
      collectSequenceEvent(children.front());
  });
  for (semantic::SVAssertionInstanceExpressionOp instance : sequenceEvents) {
    if (instance.getLocalVariableCount() != 0) {
      emitError(getSemanticLocation(instance))
          << "sequence event controls with local variables are not "
             "executable by the bounded endpoint monitor";
      invalid = true;
      continue;
    }
    auto symbol =
        semanticSymbols.find(instance.getReferencedSymbol().getLeafReference());
    auto sequence =
        symbol == semanticSymbols.end()
            ? semantic::SVSequenceSymbolOp{}
            : dyn_cast<semantic::SVSequenceSymbolOp>(symbol->second);
    if (!sequence) {
      emitError(getSemanticLocation(instance))
          << "sequence event control does not resolve to a named sequence";
      invalid = true;
      continue;
    }
    if (instance.getArgumentCount() != 0) {
      bool automaticArgument = false;
      instance->walk([&](Operation *nested) {
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto found = reference
                         ? semanticSymbols.find(reference.getLeafReference())
                         : semanticSymbols.end();
        automaticArgument |= found != semanticSymbols.end() &&
                             isAutomaticLocalSymbol(found->second);
      });
      if (automaticArgument) {
        emitError(getSemanticLocation(instance))
            << "arguments of a sequence event control shall be static";
        invalid = true;
        continue;
      }
      auto node = instance->getAttrOfType<IntegerAttr>("node_id");
      std::string suffix =
          "$event" + std::to_string(node ? node.getValue().getZExtValue() : 0);
      std::string path = (getHierarchyName(sequence) + "." + suffix).str();
      OpBuilder declarationBuilder(context);
      declarationBuilder.setInsertionPointAfter(sequence);
      auto declaration = cast<semantic::SVSequenceSymbolOp>(
          declarationBuilder.cloneWithoutRegions(*sequence));
      declaration->setAttr(SymbolTable::getSymbolAttrName(),
                           declarationBuilder.getStringAttr(
                               sequence.getSymName() + "." + suffix));
      declaration->setAttr("hierarchical_name",
                           declarationBuilder.getStringAttr(path));
      declaration.setPortCount(0);
      declaration.setPortSymbolsAttr(declarationBuilder.getArrayAttr({}));
      declaration.setPortPathsAttr(declarationBuilder.getArrayAttr({}));
      declaration.setHasDefaultInstance(true);
      Block *body = new Block;
      declaration->getRegion(0).push_back(body);
      declarationBuilder.setInsertionPointToEnd(body);
      Operation *own = declarationBuilder.clone(*instance);
      own->setAttr("referenced_path", declarationBuilder.getStringAttr(path));
      instance->setAttr("referenced_path",
                        declarationBuilder.getStringAttr(path));
      sequence = declaration;
    }
    bool firstEndpointUse =
        !sim::has<sim::metadata::SequenceEndpointEvent>(sequence);
    sim::mark<sim::metadata::SequenceEndpointEvent>(sequence);
    if (!firstEndpointUse)
      continue;

    // IEEE 1800-2017 16.13.6 applies sampled-function clock inference to a
    // sequence instantiated in an event expression. Materialize the available
    // default clock only for a sequence that actually needs an endpoint
    // monitor; ordinary sequence declarations retain their compact AST.
    SmallVector<Operation *> declarationChildren = getChildren(sequence);
    auto defaultInstance =
        declarationChildren.size() == 1
            ? dyn_cast<semantic::SVAssertionInstanceExpressionOp>(
                  declarationChildren.front())
            : semantic::SVAssertionInstanceExpressionOp{};
    SmallVector<Operation *> defaultInstanceChildren =
        defaultInstance ? getChildren(defaultInstance)
                        : SmallVector<Operation *>{};
    Operation *declarationBody =
        defaultInstance && defaultInstance.getHasExpandedBody() &&
                defaultInstanceChildren.size() ==
                    1 + defaultInstance.getArgumentCount()
            ? defaultInstanceChildren.front()
            : nullptr;
    if (!declarationBody ||
        isa<semantic::SVClockingAssertionExprOp>(declarationBody))
      continue;
    auto defaultClock =
        sequence->getAttrOfType<SymbolRefAttr>("default_clocking_symbol");
    auto clockingSymbol =
        defaultClock ? semanticSymbols.find(defaultClock.getLeafReference())
                     : semanticSymbols.end();
    auto clocking = clockingSymbol == semanticSymbols.end()
                        ? semantic::SVClockingBlockSymbolOp{}
                        : dyn_cast<semantic::SVClockingBlockSymbolOp>(
                              clockingSymbol->second);
    if (!clocking)
      continue;
    SmallVector<Operation *> clockingChildren = getChildren(clocking);
    auto clockEvent = llvm::find_if(clockingChildren, [](Operation *child) {
      return isa<semantic::SVSignalEventControlOp,
                 semantic::SVEventListControlOp>(child);
    });
    if (clockEvent == clockingChildren.end())
      continue;
    OpBuilder endpointBuilder(context);
    endpointBuilder.setInsertionPointToEnd(&sequence->getRegion(0).front());
    Operation *resolvedClock = endpointBuilder.clone(**clockEvent);
    sim::mark<sim::metadata::SequenceEndpointDefaultClock>(resolvedClock);
  }

  // Freeze the normalized storage type of every assertion local on its
  // expanded instance. Local declarations remain in the semantic symbol
  // inventory rather than the executable code unit, while the monitor needs
  // their exact types to materialize per-attempt state after isolation.
  semanticRoot->walk([&](semantic::SVAssertionInstanceExpressionOp instance) {
    SmallVector<Attribute> types;
    for (Attribute attribute : instance.getLocalVariableSymbols()) {
      auto reference = dyn_cast<SymbolRefAttr>(attribute);
      if (!reference) {
        emitError(getSemanticLocation(instance))
            << "assertion local variable has an invalid symbol reference";
        invalid = true;
        return;
      }
      auto symbol = semanticSymbols.find(reference.getLeafReference());
      auto local =
          symbol == semanticSymbols.end()
              ? semantic::SVLocalAssertionVarSymbolOp{}
              : dyn_cast<semantic::SVLocalAssertionVarSymbolOp>(symbol->second);
      FailureOr<Type> type =
          local ? getNormalizedSemanticType(local) : FailureOr<Type>(failure());
      if (!local || failed(type)) {
        emitError(getSemanticLocation(instance))
            << "assertion local variable does not resolve to an executable "
               "type";
        invalid = true;
        return;
      }
      types.push_back(TypeAttr::get(*type));
    }
    sim::set<sim::metadata::AssertionLocalTypes>(
        instance, ArrayAttr::get(context, types));
    // IEEE 1800-2023 16.8.2: an assignment to an input local formal does not
    // reach its actual, and the bounded monitor gives a nested instance's
    // formal the cell of its actual.
    if (!instance->getParentOfType<semantic::SVAssertionInstanceExpressionOp>())
      return;
    for (auto [formal, path] :
         llvm::zip_equal(instance.getArgumentFormalSymbols(),
                         instance.getArgumentFormalPaths())) {
      auto symbol = semanticSymbols.find(
          cast<SymbolRefAttr>(formal).getLeafReference());
      auto port = symbol == semanticSymbols.end()
                      ? semantic::SVAssertionPortSymbolOp{}
                      : dyn_cast<semantic::SVAssertionPortSymbolOp>(
                            symbol->second);
      if (!port || !port.getIsLocalVariable() ||
          port.getDirection().value_or(semantic::SVArgumentDirection::In) !=
              semantic::SVArgumentDirection::In)
        continue;
      instance->walk([this, path = path](
                         semantic::SVAssignmentExpressionOp assignment) {
        SmallVector<Operation *> operands = getChildren(assignment);
        auto target = operands.empty()
                          ? StringAttr{}
                          : operands.front()->getAttrOfType<StringAttr>(
                                "referenced_path");
        if (target != path)
          return;
        emitError(getSemanticLocation(assignment))
            << "assigning to an input local formal of a nested assertion "
               "instance is not executable by the bounded monitor";
        invalid = true;
      });
    }
  });

  // IEEE 1800-2017 23.2.2.4 allows a default value only on an input port, so an
  // initializer on an output port is not a port default: 23.2.2.3 makes an
  // explicitly typed output port a variable, and the initializer is that
  // variable's declaration assignment. IEEE 1800-2017 10.5 requires it to be
  // applied before any initial or always procedure starts.
  //
  // The frontend mirrors slang, which parents the expression under the port
  // symbol where nothing consumes it. Give it to the port's variable so the
  // ordinary static-initializer path below picks it up.
  semanticRoot->walk([&](semantic::SVPortSymbolOp port) {
    if (port.getDirection() != semantic::SVArgumentDirection::Out)
      return;
    SmallVector<Operation *> initializer = getChildren(port);
    if (initializer.size() != 1)
      return;
    Operation *body = port->getParentOp();
    if (!body)
      return;
    StringRef portPath = getHierarchyName(port);
    for (Operation *sibling : getChildren(body)) {
      auto variable = dyn_cast<semantic::SVVariableSymbolOp>(sibling);
      if (!variable || getHierarchyName(variable) != portPath ||
          !getChildren(variable).empty())
        continue;
      Region &target = variable.getBody();
      if (target.empty())
        target.emplaceBlock();
      initializer.front()->moveBefore(&target.front(), target.front().end());
      break;
    }
  });

  semanticRoot->walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (isCompileTimeOnlyInstanceMember(op))
      return;
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(op);
        subroutine && subroutine.getIsBuiltin().value_or(false))
      return;
    auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(op);
    bool staticInitializer =
        property &&
        property.getLifetime() == semantic::SVVariableLifetime::Static &&
        !getChildren(property).empty();
    auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
    bool initializedStaticLocal =
        variable &&
        variable.getLifetime() == semantic::SVVariableLifetime::Static &&
        isNestedInCodeUnit(variable) && !getChildren(variable).empty();
    bool designInitializer = variable && !isNestedInCodeUnit(variable) &&
                             !isAutomaticLocalSymbol(variable) &&
                             !getChildren(variable).empty();
    auto net = dyn_cast<semantic::SVNetSymbolOp>(op);
    bool netInitializer = net && !getNetInitializerExpressions(net).empty();
    if (isCodeUnit(op) ||
        (isa<semantic::SVSystemTimingCheckSymbolOp>(op) &&
         sim::has<sim::metadata::BasicTimingCheck>(op)) ||
        staticInitializer || initializedStaticLocal || designInitializer ||
        netInitializer || sim::has<sim::metadata::SequenceEndpointEvent>(op) ||
        (isa<semantic::SVClockingBlockSymbolOp>(op) &&
         (op->hasAttr(clockingEventMonitorRequiredAttrName) ||
          op->hasAttr(clockingEventListAttrName))))
      sourceUnits.push_back(op);
  });

  // Enum identity is intentionally erased when semantic values are normalized
  // to executable packed types. Freeze the frontend's exact enumerator
  // inventory on enum operations before code units are cloned so lowering can
  // preserve the LRM membership and name lookups without consulting semantic
  // symbols. The frontend inventory is required because anonymous and local
  // typedef enums do not necessarily have a standalone semantic declaration.
  struct EnumMethodInventory {
    ArrayAttr values;
    ArrayAttr names;
  };
  llvm::DenseMap<Type, EnumMethodInventory> enumMethodInventories;
  llvm::DenseSet<Type> ambiguousEnumMethodInventories;
  semanticRoot.walk([&](Operation *operation) {
    if (auto enumeration = dyn_cast<semantic::SVEnumTypeOp>(operation)) {
      enumDeclarations.try_emplace(enumeration.getSemanticType(), enumeration);
      return;
    }
    auto call = dyn_cast<semantic::SVCallExpressionOp>(operation);
    if (!call)
      return;
    ArrayAttr values = call.getEnumMethodValuesAttr();
    ArrayAttr names = call.getEnumMethodNamesAttr();
    SmallVector<Operation *> arguments = getChildren(call);
    if (!values || values.empty() || !names || names.size() != values.size() ||
        arguments.empty())
      return;
    auto receiverType =
        arguments.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!receiverType || !isa<semantic::EnumType>(receiverType.getValue()))
      return;
    Type type = receiverType.getValue();
    auto [iterator, inserted] = enumMethodInventories.try_emplace(
        type, EnumMethodInventory{values, names});
    if (!inserted && (iterator->second.values != values ||
                      iterator->second.names != names)) {
      enumMethodInventories.erase(iterator);
      ambiguousEnumMethodInventories.insert(type);
    }
  });
  auto freezeEnumTypeValues =
      [&](Operation *owner, Type semanticType, ArrayAttr spellings,
          StringRef description) -> FailureOr<ArrayAttr> {
    FailureOr<Type> normalized =
        normalizeSemanticType(semanticType, getSemanticLocation(owner), owner);
    if (failed(normalized))
      return failure();
    Type scalar = sim::getPackedScalarType(*normalized);
    std::optional<unsigned> width =
        scalar ? sim::getPackedWidth(scalar) : std::nullopt;
    if (!isa<semantic::EnumType>(semanticType) || !spellings ||
        spellings.empty()) {
      emitError(getSemanticLocation(owner))
          << description << " has no valid enumerator inventory";
      return failure();
    }
    if (!width) {
      emitError(getSemanticLocation(owner))
          << description << " has a non-integral enum type";
      return failure();
    }
    unsigned enumWidth = width.value();
    SmallVector<Attribute> values;
    values.reserve(spellings.size());
    Type planeType = IntegerType::get(context, enumWidth);
    for (Attribute attribute : spellings) {
      auto spelling = dyn_cast<StringAttr>(attribute);
      FailureOr<ParsedConstant> parsed =
          spelling ? parseSVInteger(spelling.getValue(), enumWidth,
                                    getSemanticLocation(owner))
                   : FailureOr<ParsedConstant>(failure());
      if (failed(parsed)) {
        emitError(getSemanticLocation(owner))
            << description << " has a malformed enumerator value";
        return failure();
      }
      ArrayAttr planes = ArrayAttr::get(
          context, {IntegerAttr::get(planeType, parsed->value),
                    IntegerAttr::get(planeType, parsed->unknown)});
      values.push_back(sim::FrozenConstantAttr::get(
          context, *normalized, planes, isSignedSemanticType(semanticType)));
    }
    return ArrayAttr::get(context, values);
  };
  auto freezeEnumValues = [&](Operation *owner, Operation *typedValue,
                              ArrayAttr spellings,
                              StringRef description) -> FailureOr<ArrayAttr> {
    auto semanticType = typedValue->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType) {
      emitError(getSemanticLocation(owner))
          << description << " has no valid enumerator inventory";
      return failure();
    }
    return freezeEnumTypeValues(owner, semanticType.getValue(), spellings,
                                description);
  };
  // The frontend's exact domain of every enum type, which also covers types
  // with no imported declaration. Equal display names from different scopes
  // are ambiguous and left unnamed.
  llvm::DenseMap<Type, EnumMethodInventory> frozenEnumInventories;
  llvm::DenseSet<Type> ambiguousFrozenEnumInventories;
  if (auto domains = module->getAttrOfType<ArrayAttr>("talos.enum_domains"))
    for (Attribute attribute : domains) {
      auto domain = dyn_cast<DictionaryAttr>(attribute);
      auto type = domain ? domain.getAs<TypeAttr>("type") : TypeAttr();
      auto values = domain ? domain.getAs<ArrayAttr>("values") : ArrayAttr();
      auto names = domain ? domain.getAs<ArrayAttr>("names") : ArrayAttr();
      if (!type || !values || !names || values.size() != names.size())
        continue;
      auto [entry, inserted] = frozenEnumInventories.try_emplace(
          type.getValue(), EnumMethodInventory{values, names});
      if (!inserted &&
          (entry->second.values != values || entry->second.names != names))
        ambiguousFrozenEnumInventories.insert(type.getValue());
    }
  // Enumerator values and names of `type` in declaration order.
  auto lookupEnumInventory =
      [&](Type type) -> FailureOr<std::optional<EnumMethodInventory>> {
    if (auto declaration = enumDeclarations.find(type);
        declaration != enumDeclarations.end()) {
      SmallVector<Attribute> values;
      SmallVector<Attribute> names;
      for (Operation *member : getChildren(declaration->second)) {
        auto enumerator = dyn_cast<semantic::SVEnumValueSymbolOp>(member);
        if (!enumerator)
          continue;
        auto value = enumerator->getAttrOfType<StringAttr>("constant_value");
        auto name = enumerator->getAttrOfType<StringAttr>("name");
        if (!value || !name) {
          emitError(getSemanticLocation(enumerator))
              << "formatted enum has malformed declaration inventory";
          return failure();
        }
        values.push_back(value);
        names.push_back(name);
      }
      return std::optional<EnumMethodInventory>(EnumMethodInventory{
          ArrayAttr::get(context, values), ArrayAttr::get(context, names)});
    }
    if (auto inventory = enumMethodInventories.find(type);
        inventory != enumMethodInventories.end() &&
        !ambiguousEnumMethodInventories.contains(type))
      return std::optional<EnumMethodInventory>(inventory->second);
    if (auto inventory = frozenEnumInventories.find(type);
        inventory != frozenEnumInventories.end() &&
        !ambiguousFrozenEnumInventories.contains(type))
      return std::optional<EnumMethodInventory>(inventory->second);
    return std::optional<EnumMethodInventory>();
  };
  // IEEE 1800-2023 21.2.1.6: an assignment pattern traverses unpacked types
  // and packed structures down to their singular elements, and prints each
  // enum element by name.
  std::function<void(Type, llvm::SetVector<Type> &)> collectPatternEnums =
      [&](Type type, llvm::SetVector<Type> &enums) {
        if (isa<semantic::EnumType>(type)) {
          enums.insert(type);
        } else if (auto aggregate =
                       dyn_cast<semantic::SourceAggregateType>(type)) {
          for (Attribute field : aggregate.getFields())
            if (auto dictionary = dyn_cast<DictionaryAttr>(field))
              if (auto fieldType = dictionary.getAs<TypeAttr>("type"))
                collectPatternEnums(fieldType.getValue(), enums);
        } else if (auto array =
                       dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
          collectPatternEnums(array.getElementType(), enums);
        } else if (auto array = dyn_cast<semantic::UnpackedArrayType>(type)) {
          collectPatternEnums(array.getElementType(), enums);
        } else if (auto queue = dyn_cast<semantic::QueueType>(type)) {
          collectPatternEnums(queue.getElementType(), enums);
        } else if (auto array = dyn_cast<semantic::DynArrayType>(type)) {
          collectPatternEnums(array.getElementType(), enums);
        } else if (auto assoc = dyn_cast<semantic::AssocArrayType>(type)) {
          collectPatternEnums(assoc.getKeyType(), enums);
          collectPatternEnums(assoc.getElementType(), enums);
        }
      };

  semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
    bool outputCall =
        call.getIsSystemCall() &&
        llvm::StringSwitch<bool>(call.getCalleeName())
            .Cases({"$strobe",   "$strobeb",   "$strobeo",   "$strobeh",
                    "$fstrobe",  "$fstrobeb",  "$fstrobeo",  "$fstrobeh",
                    "$monitor",  "$monitorb",  "$monitoro",  "$monitorh",
                    "$fmonitor", "$fmonitorb", "$fmonitoro", "$fmonitorh",
                    "$display",  "$displayb",  "$displayo",  "$displayh",
                    "$write",    "$writeb",    "$writeo",    "$writeh",
                    "$fdisplay", "$fdisplayb", "$fdisplayo", "$fdisplayh",
                    "$fwrite",   "$fwriteb",   "$fwriteo",   "$fwriteh",
                    "$info",     "$warning",   "$error",     "$fatal",
                    "$swrite",   "$swriteb",   "$swriteo",   "$swriteh",
                    "$sformat",  "$sformatf",  "$psprintf"},
                   true)
            .Default(false);
    if (outputCall) {
      // IEEE 1800-2017 21.2.1.7: %p renders a valid enumeration value by
      // its declared mnemonic. Preserve both the packed value and a compact
      // name selection; ordinary numeric conversions continue to use the
      // packed half of the resulting runtime argument.
      for (Operation *argument : getChildren(call)) {
        auto type = argument->getAttrOfType<TypeAttr>("semantic_type");
        if (!type)
          continue;
        llvm::SetVector<Type> enums;
        collectPatternEnums(type.getValue(), enums);
        SmallVector<Attribute> formats;
        for (Type enumType : enums) {
          FailureOr<std::optional<EnumMethodInventory>> inventory =
              lookupEnumInventory(enumType);
          if (failed(inventory)) {
            invalid = true;
            continue;
          }
          // Numeric and default output formats need only the packed enum
          // value (IEEE 1800-2017 21.2.1.2). Leave an enum without an
          // inventory unnamed; lowering diagnoses it only if the format
          // actually selects 21.2.1.6 assignment-pattern rendering.
          if (!*inventory)
            continue;
          FailureOr<ArrayAttr> values = freezeEnumTypeValues(
              call, enumType, (*inventory)->values, "formatted enum");
          if (failed(values)) {
            invalid = true;
            continue;
          }
          if (enumType == type.getValue()) {
            sim::set<sim::metadata::EnumFormatValues>(argument, *values);
            sim::set<sim::metadata::EnumFormatNames>(argument,
                                                     (*inventory)->names);
          }
          formats.push_back(sim::EnumFormatAttr::get(context, enumType, *values,
                                                     (*inventory)->names));
        }
        if (!formats.empty())
          sim::set<sim::metadata::EnumFormats>(
              argument, ArrayAttr::get(context, formats));
      }
    }
    ArrayAttr spellings = call.getEnumMethodValuesAttr();
    bool enumMethod =
        call.getIsSystemCall() && spellings &&
        llvm::StringSwitch<bool>(call.getCalleeName())
            .Cases({"first", "last", "next", "prev", "num", "name"}, true)
            .Default(false);
    if (enumMethod) {
      SmallVector<Operation *> arguments = getChildren(call);
      bool arityValid =
          (call.getCalleeName() == "next" || call.getCalleeName() == "prev")
              ? arguments.size() == 1 || arguments.size() == 2
              : arguments.size() == 1;
      if (!arityValid || !spellings || spellings.empty()) {
        emitError(getSemanticLocation(call))
            << "enum " << call.getCalleeName()
            << "() has no valid enumerator inventory";
        invalid = true;
        return;
      }
      FailureOr<ArrayAttr> values =
          freezeEnumValues(call, arguments.front(), spellings,
                           ("enum " + call.getCalleeName() + "()").str());
      if (failed(values)) {
        invalid = true;
        return;
      }
      sim::set<sim::metadata::EnumMethodValues>(call, *values);
      if (call.getCalleeName() == "name") {
        ArrayAttr names = call.getEnumMethodNamesAttr();
        if (!names || names.empty() || names.size() != spellings.size()) {
          emitError(getSemanticLocation(call))
              << "enum name() has no valid enumerator names";
          invalid = true;
          return;
        }
        sim::set<sim::metadata::EnumMethodNames>(call, names);
      }
      return;
    }
    if (call.getCalleeName() != "$cast")
      return;
    SmallVector<Operation *> arguments = getChildren(call);
    if (arguments.size() != 2)
      return;
    std::optional<semantic::SVDynamicCastKind> kind = call.getDynamicCastKind();
    if (!kind) {
      emitError(getSemanticLocation(call))
          << "$cast has no valid elaborated cast classification";
      invalid = true;
      return;
    }
    // IEEE 1800-2017 6.24.2: the task form of $cast reports a failed cast as
    // a run-time error, while the function form reports it through its 0
    // result. A `void'($cast(...))` statement is still the function form --
    // 13.4.1 casts a call to void to use it as a statement -- so it must not
    // take the task form's error path.
    if (isa<semantic::SVExpressionStatementOp>(call->getParentOp()) &&
        !call.getIsVoidCasted())
      sim::mark<sim::metadata::DynamicCastTask>(call);
    if (*kind != semantic::SVDynamicCastKind::EnumMembership)
      return;
    Operation *destination = arguments.front();
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(destination)) {
      SmallVector<Operation *> children = getChildren(assignment);
      if (children.size() == 2 &&
          isa<semantic::SVEmptyArgumentExpressionOp>(children[1]))
        destination = children.front();
    }
    auto semanticType = destination->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType || !isa<semantic::EnumType>(semanticType.getValue())) {
      emitError(getSemanticLocation(call))
          << "enum $cast destination has no elaborated enum type";
      invalid = true;
      return;
    }
    FailureOr<ArrayAttr> values = freezeEnumValues(
        call, destination, call.getDynamicCastEnumValuesAttr(), "enum $cast");
    if (failed(values)) {
      invalid = true;
      return;
    }
    sim::set<sim::metadata::DynamicCastEnumValues>(call, *values);
  });

  // Assign compact, collision-free IDs from sorted elaborated paths. These
  // IDs cross both native and bytecode ABIs, so unchecked truncated hashes
  // are not acceptable.
  llvm::StringSet<> controlPaths;
  llvm::StringSet<> resumableControlPaths;
  llvm::StringSet<> externalControlPaths;
  llvm::StringSet<> staticPaths;
  // Whether `disable` lies in the block it targets, in the same process: no
  // fork branch separates the two.
  auto disablesOwnBlock = [](semantic::SVDisableStatementOp disable,
                             StringRef path) {
    for (Operation *parent = disable->getParentOp(); parent;
         parent = parent->getParentOp()) {
      auto block = dyn_cast<semantic::SVBlockStatementOp>(parent);
      if (!block)
        continue;
      if (auto blockPath = block.getBlockPathAttr();
          blockPath && blockPath.getValue() == path)
        return true;
      if (block.getBlockKind() != semantic::SVStatementBlockKind::Sequential)
        return false;
    }
    return false;
  };
  semanticRoot->walk([&](Operation *op) {
    if (auto block = dyn_cast<semantic::SVBlockStatementOp>(op)) {
      if (auto path = block.getBlockPathAttr())
        controlPaths.insert(path.getValue());
    } else if (auto disable = dyn_cast<semantic::SVDisableStatementOp>(op)) {
      if (auto path = disable.getTargetPathAttr()) {
        controlPaths.insert(path.getValue());
        resumableControlPaths.insert(path.getValue());
        if (!disablesOwnBlock(disable, path.getValue()))
          externalControlPaths.insert(path.getValue());
      }
    } else if (auto declaration =
                   dyn_cast<semantic::SVVariableDeclStatementOp>(op)) {
      staticPaths.insert(declaration.getReferencedPath());
    }
  });
  // IEEE 1800-2023 16.4.4: disabling the outermost scope of a procedure
  // flushes its deferred assertion report queue; disabling a task or an inner
  // scope does not. The runtime cannot tell them apart from the position of
  // the disabled activation: a task's activation can be the first control of
  // a procedure whose own block is unnamed.
  llvm::StringSet<> outermostScopePaths;
  semanticRoot->walk([&](semantic::SVBlockStatementOp block) {
    if (auto path = block.getBlockPathAttr();
        path && resumableControlPaths.contains(path.getValue()))
      sim::mark<sim::metadata::ResumableControlTarget>(block);
    if (auto path = block.getBlockPathAttr();
        path && externalControlPaths.contains(path.getValue()))
      sim::mark<sim::metadata::ExternalControlTarget>(block);
    Operation *parent = block->getParentOp();
    // Timing controls, stacked or not, open no scope (9.4).
    while (isa_and_nonnull<semantic::SVTimedStatementOp>(parent))
      parent = parent->getParentOp();
    if (auto path = block.getBlockPathAttr();
        path && isa_and_nonnull<semantic::SVProceduralBlockSymbolOp>(parent))
      outermostScopePaths.insert(path.getValue());
  });
  semanticRoot->walk([&](semantic::SVDisableStatementOp disable) {
    if (auto path = disable.getTargetPathAttr();
        path && outermostScopePaths.contains(path.getValue()))
      sim::mark<sim::metadata::OutermostScopeDisable>(disable);
  });
  auto assignPathIDs = [&](llvm::StringSet<> &paths, StringRef attrName) {
    SmallVector<StringRef> ordered;
    ordered.reserve(paths.size());
    for (const auto &path : paths)
      ordered.push_back(path.getKey());
    llvm::sort(ordered);
    llvm::StringMap<uint64_t> ids;
    for (auto [index, path] : llvm::enumerate(ordered))
      ids[path] = index + 1;
    semanticRoot->walk([&](Operation *op) {
      StringAttr path;
      if (attrName == sim::metadata::ControlTargetId::getNameStr()) {
        if (auto block = dyn_cast<semantic::SVBlockStatementOp>(op))
          path = block.getBlockPathAttr();
        else if (auto disable = dyn_cast<semantic::SVDisableStatementOp>(op))
          path = disable.getTargetPathAttr();
        else if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(op);
                 subroutine && subroutine.getSubroutineKind() ==
                                   semantic::SVSubroutineKind::Task)
          path = subroutine.getHierarchicalNameAttr();
      } else if (auto declaration =
                     dyn_cast<semantic::SVVariableDeclStatementOp>(op)) {
        path = StringAttr::get(context, declaration.getReferencedPath());
      }
      if (path && ids.contains(path.getValue()))
        op->setAttr(attrName, IntegerAttr::get(IntegerType::get(context, 64),
                                               ids.lookup(path.getValue())));
    });
  };
  assignPathIDs(controlPaths, sim::metadata::ControlTargetId::getNameStr());
  assignPathIDs(staticPaths, sim::metadata::StaticSiteId::getNameStr());

  // IEEE 1800-2017 19.3 (and IEEE 1800-2023 19.3) permits @@ sampling at
  // the begin or end of a named block, task, function, or class method.  The
  // event registration and the instrumented definition are lowered in
  // separate units, so freeze their common identity while the complete
  // semantic symbol namespace is still available.
  //
  // Keep this namespace distinct from the compact control-target indices
  // above.  Bit 62 is reserved for block-event targets; the remaining bits
  // are a stable hash of the canonical semantic target identity.  A compiler
  // diagnostic, rather than accidental aliasing, handles the vanishingly
  // unlikely hash collision.
  struct CoverageBlockEventTarget {
    Operation *definition = nullptr;
    uint64_t id = 0;
  };
  llvm::DenseMap<Operation *, CoverageBlockEventTarget>
      coverageBlockEventTargets;
  llvm::DenseMap<uint64_t, Operation *> coverageBlockEventIDs;
  llvm::StringMap<uint64_t> coverageBlockEventBlockIDs;
  llvm::StringMap<Operation *> coverageBlockEventBlockSymbols;
  constexpr uint64_t coverageBlockEventIDDomain = uint64_t{1} << 62;
  auto makeCoverageBlockEventTarget =
      [&](Operation *referenceExpression,
          Operation *referencedDefinition) -> CoverageBlockEventTarget * {
    Operation *definition = referencedDefinition;
    // A class member reference can name the prototype wrapper retained by
    // the frontend.  Instrument the executable method nested in that wrapper
    // while also preserving the ID on the referenced definition below.
    if (auto method = getClassMethod(definition))
      definition = method;
    if (!isa_and_nonnull<semantic::SVSubroutineSymbolOp,
                         semantic::SVStatementBlockSymbolOp>(definition)) {
      emitError(getSemanticLocation(referenceExpression))
          << "covergroup block-event target must resolve to a named block, "
             "task, function, or class method";
      invalid = true;
      return nullptr;
    }
    StringRef hierarchy = getHierarchyName(definition);
    if (hierarchy.empty()) {
      emitError(getSemanticLocation(referenceExpression))
          << "covergroup block-event target has no canonical semantic "
             "identity";
      invalid = true;
      return nullptr;
    }
    auto [entry, inserted] = coverageBlockEventTargets.try_emplace(definition);
    if (!inserted)
      return &entry->second;

    std::string identity =
        (Twine("coverage-block-event-target|") +
         definition->getName().getStringRef() + "|" + hierarchy)
            .str();
    uint64_t id =
        coverageBlockEventIDDomain |
        (stableCodeUnitID(identity) & (coverageBlockEventIDDomain - 1));
    auto [collision, unique] =
        coverageBlockEventIDs.try_emplace(id, definition);
    if (!unique && collision->second != definition) {
      emitError(getSemanticLocation(referenceExpression))
          << "stable covergroup block-event target ID collision for '"
          << hierarchy << "'";
      emitError(getSemanticLocation(collision->second))
          << "conflicting covergroup block-event target is here";
      invalid = true;
      coverageBlockEventTargets.erase(entry);
      return nullptr;
    }
    entry->second = {definition, id};
    return &entry->second;
  };

  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    if (covergroup.getCoverageEventKind() !=
        semantic::SVCoverageEventKind::Block)
      return;
    semantic::SVBlockEventListControlOp control;
    for (Operation *child : getChildren(covergroup)) {
      auto candidate = dyn_cast<semantic::SVBlockEventListControlOp>(child);
      if (!candidate)
        continue;
      if (control) {
        emitError(getSemanticLocation(candidate))
            << "covergroup has more than one block-event control";
        invalid = true;
        return;
      }
      control = candidate;
    }
    if (!control) {
      emitError(getSemanticLocation(covergroup))
          << "block-event covergroup has no typed event control";
      invalid = true;
      return;
    }
    SmallVector<Operation *> expressions = getChildren(control);
    if (expressions.empty() ||
        expressions.size() != control.getEventKinds().size()) {
      emitError(getSemanticLocation(control))
          << "block-event target and kind counts differ";
      invalid = true;
      return;
    }
    for (Operation *expression : expressions) {
      auto reference =
          expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto path = expression->getAttrOfType<StringAttr>("referenced_path");
      auto found = reference
                       ? semanticSymbols.find(reference.getLeafReference())
                       : semanticSymbols.end();
      if (!reference || !path || found == semanticSymbols.end()) {
        emitError(getSemanticLocation(expression))
            << "block-event target has no resolved semantic symbol and path";
        invalid = true;
        continue;
      }
      Operation *referencedDefinition = found->second;
      CoverageBlockEventTarget *target =
          makeCoverageBlockEventTarget(expression, referencedDefinition);
      if (!target)
        continue;
      StringRef hierarchy = getHierarchyName(target->definition);
      IntegerAttr id =
          IntegerAttr::get(IntegerType::get(context, 64), target->id);
      cov::set<cov::BlockEventTargetId>(expression, id);
      cov::set<cov::BlockEventTargetId>(referencedDefinition, id);
      cov::set<cov::BlockEventTargetId>(target->definition, id);
      if (auto subroutine =
              dyn_cast<semantic::SVSubroutineSymbolOp>(target->definition);
          subroutine && getOwningClass(subroutine) &&
          !subroutine.getIsStatic().value_or(false))
        cov::mark<cov::BlockEventInstanceMethod>(expression);
      if (isa<semantic::SVStatementBlockSymbolOp>(target->definition)) {
        auto [it, inserted] =
            coverageBlockEventBlockIDs.try_emplace(hierarchy, target->id);
        coverageBlockEventBlockSymbols.try_emplace(hierarchy,
                                                   target->definition);
        if (!inserted && it->second != target->id) {
          emitError(getSemanticLocation(expression))
              << "named block has conflicting block-event target IDs";
          invalid = true;
        }
      }
    }
  });

  llvm::StringSet<> materializedCoverageBlockEvents;
  semanticRoot->walk([&](semantic::SVBlockStatementOp block) {
    auto path = block.getBlockPathAttr();
    if (!path)
      return;
    auto target = coverageBlockEventBlockIDs.find(path.getValue());
    if (target == coverageBlockEventBlockIDs.end())
      return;
    cov::set<cov::BlockEventTargetId>(
        block, IntegerAttr::get(IntegerType::get(context, 64), target->second));
    if (!materializedCoverageBlockEvents.insert(path.getValue()).second) {
      emitError(getSemanticLocation(block))
          << "named block event target has more than one executable "
             "definition";
      invalid = true;
    }
  });
  for (const auto &target : coverageBlockEventBlockIDs)
    if (!materializedCoverageBlockEvents.contains(target.getKey())) {
      Operation *symbol =
          coverageBlockEventBlockSymbols.lookup(target.getKey());
      emitError(symbol ? getSemanticLocation(symbol)
                       : getSemanticLocation(semanticRoot))
          << "named block event target has no executable block definition";
      invalid = true;
    }

  struct AssertionInventoryEntry {
    Operation *operation = nullptr;
    std::string path;
    std::string scope;
    uint64_t id = 0;
    uint32_t scopeDepth = 0;
    uint32_t assertionType = 0;
    uint32_t directiveType = 0;
    bool supported = false;
  };
  SmallVector<AssertionInventoryEntry> assertionInventory;
  llvm::StringMap<uint32_t> instanceScopeDepths;
  semanticRoot->walk([&](semantic::SVInstanceBodySymbolOp body) {
    if (isCompileTimeOnlyInstanceMember(body))
      return;
    auto path = body->getAttrOfType<StringAttr>("hierarchical_name");
    if (!path)
      return;
    uint32_t depth = 0;
    for (Operation *parent = body; parent; parent = parent->getParentOp())
      depth += isa<semantic::SVInstanceBodySymbolOp>(parent);
    instanceScopeDepths[path.getValue()] = depth;
  });

  auto enclosingInstance =
      [&](Operation *operation) -> semantic::SVInstanceBodySymbolOp {
    return operation
               ? operation->getParentOfType<semantic::SVInstanceBodySymbolOp>()
               : semantic::SVInstanceBodySymbolOp{};
  };
  auto assertionPath = [&](Operation *operation, StringRef scope) {
    if (auto block = dyn_cast_or_null<semantic::SVBlockStatementOp>(
            operation ? operation->getParentOp() : nullptr)) {
      SmallVector<Operation *> contents = getChildren(block);
      if (contents.size() == 1 && contents.front() == operation)
        if (auto path = block.getBlockPathAttr())
          return path.getValue().str();
    }
    auto node = operation ? operation->getAttrOfType<IntegerAttr>("node_id")
                          : IntegerAttr{};
    return (Twine(scope) + ".$assert$" +
            Twine(node ? node.getValue().getZExtValue() : 0))
        .str();
  };
  auto directiveMask = [](semantic::SVAssertionKind kind) -> uint32_t {
    switch (kind) {
    case semantic::SVAssertionKind::Assert:
      return 1;
    case semantic::SVAssertionKind::CoverProperty:
    case semantic::SVAssertionKind::CoverSequence:
      return 2;
    case semantic::SVAssertionKind::Assume:
    case semantic::SVAssertionKind::Restrict:
      return 4;
    case semantic::SVAssertionKind::Expect:
      return 1;
    }
    llvm_unreachable("unhandled assertion directive kind");
  };

  auto addQualifierReport = [&](Operation *statement,
                                semantic::SVUniquePriorityCheck qualifier) {
    if (qualifier == semantic::SVUniquePriorityCheck::None)
      return;
    semantic::SVInstanceBodySymbolOp body = enclosingInstance(statement);
    auto scopeAttr = body ? body->getAttrOfType<StringAttr>("hierarchical_name")
                          : StringAttr{};
    std::string scope = scopeAttr ? scopeAttr.getValue().str() : std::string{};
    uint32_t type = 0;
    switch (qualifier) {
    case semantic::SVUniquePriorityCheck::Unique:
      type = 32;
      break;
    case semantic::SVUniquePriorityCheck::Unique0:
      type = 64;
      break;
    case semantic::SVUniquePriorityCheck::Priority:
      type = 128;
      break;
    case semantic::SVUniquePriorityCheck::None:
      llvm_unreachable("handled above");
    }
    // IEEE 1800-2017 20.12 says directive_type is checked only for
    // assertions. Zero marks a violation-report target for which that mask is
    // intentionally ignored.
    assertionInventory.push_back({statement, assertionPath(statement, scope),
                                  scope, 0, instanceScopeDepths.lookup(scope),
                                  type, 0, true});
  };
  // Keep assertion inventory construction to one linear AST walk. This is on
  // the UVM path even when no assertion control call ultimately selects a
  // qualifier report.
  semanticRoot->walk([&](Operation *operation) {
    if (auto assertion =
            dyn_cast<semantic::SVImmediateAssertionStatementOp>(operation)) {
      semantic::SVInstanceBodySymbolOp body = enclosingInstance(assertion);
      auto scopeAttr =
          body ? body->getAttrOfType<StringAttr>("hierarchical_name")
               : StringAttr{};
      std::string scope =
          scopeAttr ? scopeAttr.getValue().str() : std::string{};
      uint32_t type =
          assertion.getIsDeferred() ? (assertion.getIsFinal() ? 8u : 4u) : 2u;
      assertionInventory.push_back(
          {assertion, assertionPath(assertion, scope), scope, 0,
           instanceScopeDepths.lookup(scope), type,
           directiveMask(assertion.getAssertionKind()), true});
      return;
    }
    if (auto assertion =
            dyn_cast<semantic::SVConcurrentAssertionStatementOp>(operation)) {
      semantic::SVInstanceBodySymbolOp body = enclosingInstance(assertion);
      auto scopeAttr =
          body ? body->getAttrOfType<StringAttr>("hierarchical_name")
               : StringAttr{};
      std::string scope =
          scopeAttr ? scopeAttr.getValue().str() : std::string{};
      uint32_t type =
          assertion.getAssertionKind() == semantic::SVAssertionKind::Expect
              ? 16u
              : 1u;
      assertionInventory.push_back(
          {assertion, assertionPath(assertion, scope), scope, 0,
           instanceScopeDepths.lookup(scope), type,
           directiveMask(assertion.getAssertionKind()), type == 1});
      return;
    }
    if (auto statement =
            dyn_cast<semantic::SVConditionalStatementOp>(operation))
      addQualifierReport(statement, statement.getCheckKind());
    else if (auto statement = dyn_cast<semantic::SVCaseStatementOp>(operation))
      addQualifierReport(statement, statement.getCheckKind());
    else if (auto statement =
                 dyn_cast<semantic::SVPatternCaseStatementOp>(operation))
      addQualifierReport(statement, statement.getCheckKind());
  });

  llvm::sort(assertionInventory, [](const AssertionInventoryEntry &left,
                                    const AssertionInventoryEntry &right) {
    return left.path < right.path;
  });
  uint64_t nextAssertionID = controlPaths.size() + 1;
  for (AssertionInventoryEntry &entry : assertionInventory) {
    if (!entry.supported)
      continue;
    if (auto block = dyn_cast_or_null<semantic::SVBlockStatementOp>(
            entry.operation->getParentOp()))
      if (auto target = sim::get<sim::metadata::ControlTargetId>(block))
        entry.id = target.getValue().getZExtValue();
    if (entry.id == 0)
      entry.id = nextAssertionID++;
  }

  if (!module.getOps<upf::UPFAssertionControlOp>().empty()) {
    SymbolTableCollection symbols;
    auto domains = module.getOps<upf::UPFDomainOp>();
    auto owningDomain = [&](StringRef scope) {
      upf::UPFDomainOp owner;
      size_t mostSpecific = 0;
      for (auto domain : domains) {
        if (!domain.containsPath(scope))
          continue;
        auto extent = domain.getExtentAttr();
        ArrayAttr roots = extent ? extent.getIncluded() : domain.getElements();
        for (StringAttr root : roots.getAsRange<StringAttr>()) {
          StringRef path = root.getValue();
          if (path.size() > mostSpecific && upf::isWithinPath(scope, path)) {
            mostSpecific = path.size();
            owner = domain;
          }
        }
      }
      return owner;
    };
    // The assertion inventory uses IEEE 1800's mask for concurrent and
    // immediate assertions, including observed and final deferred assertions.
    constexpr uint32_t executableAssertionTypes = 15u;
    for (auto control : module.getOps<upf::UPFAssertionControlOp>()) {
      auto lookupDomain = [&](FlatSymbolRefAttr ref) {
        return ref ? symbols.lookupNearestSymbolFrom<upf::UPFDomainOp>(
                         control, ref)
                   : upf::UPFDomainOp{};
      };
      auto domain = lookupDomain(control.getDomainAttr());
      auto controlling = lookupDomain(control.getControllingDomainAttr());
      if ((control.getDomainAttr() && !domain) ||
          (control.getControllingDomainAttr() && !controlling)) {
        control.emitOpError("references an unknown power domain");
        invalid = true;
        continue;
      }
      auto validate = [&](ArrayAttr selectors) {
        if (!selectors)
          return;
        for (StringAttr selector : selectors.getAsRange<StringAttr>()) {
          StringRef path = selector.getValue();
          if (instanceScopeDepths.contains(path) ||
              llvm::any_of(assertionInventory, [&](const auto &entry) {
                return entry.id && entry.path == path;
              }))
            continue;
          control.emitOpError("selector is not an instance or assertion: ")
              << path;
          invalid = true;
        }
      };
      validate(control.getElementsAttr());
      validate(control.getExcludedAttr());
      // IEEE 1801-2018 6.55 (upf.txt:12184–12196,12211–12239)
      // selects assertion identities, then assigns an activation condition.
      SmallVector<Attribute> targets;
      for (const auto &entry : assertionInventory) {
        if (!entry.id || !(entry.assertionType & executableAssertionTypes))
          continue;
        auto matches = [&](StringRef path) {
          return path == entry.path || path == entry.scope ||
                 (control.getTransitive() &&
                  upf::isWithinPath(entry.scope, path));
        };
        auto selected = [&](ArrayAttr paths) {
          return llvm::any_of(paths.getAsRange<StringAttr>(),
                              [&](StringAttr path) { return matches(path); });
        };
        auto elements = control.getElementsAttr();
        if ((elements && !selected(elements)) ||
            (!elements && !domain && !matches(control.getScope())) ||
            selected(control.getExcludedAttr()) ||
            (domain && !domain.containsPath(entry.scope)))
          continue;

        FlatSymbolRefAttr controllingDomain =
            control.getControllingDomainAttr();
        if (!control.getConditionAttr() && !controllingDomain) {
          // IEEE 1801-2018 6.55 (upf.txt:12213–12215) uses the primary
          // supply of the assertion's own domain. Assertions outside every
          // domain have no primary supply to activate the default control.
          auto owner = owningDomain(entry.scope);
          if (!owner)
            continue;
          controllingDomain =
              FlatSymbolRefAttr::get(context, owner.getSymName());
        }
        targets.push_back(upf::AssertionTargetAttr::get(
            context, entry.id, controllingDomain));
        sim::set<sim::metadata::AssertionControlTargetId>(
            entry.operation, IntegerAttr::get(IntegerType::get(context, 64),
                                              entry.id));
        sim::mark<sim::metadata::AssertionControlled>(entry.operation);
        if (control.getKind() != "suspend")
          sim::mark<sim::metadata::AssertionKillControlled>(entry.operation);
      }
      control.setTargetsAttr(ArrayAttr::get(context, targets));
    }
  }

  auto literalControlValue = [&](Operation *argument,
                                 StringRef role) -> std::optional<uint64_t> {
    auto spelling = argument
                        ? argument->getAttrOfType<StringAttr>("constant_value")
                        : StringAttr{};
    FailureOr<ParsedConstant> parsed =
        spelling ? parseSVInteger(spelling.getValue(), 64,
                                  getSemanticLocation(argument))
                 : FailureOr<ParsedConstant>(failure());
    if (failed(parsed) || !parsed->unknown.isZero()) {
      emitError(getSemanticLocation(argument))
          << "assertion-control " << role << " must be a fixed integer literal";
      invalid = true;
      return std::nullopt;
    }
    return parsed->value.getZExtValue();
  };

  semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
    StringRef name = call.getCalleeName();
    bool attemptShorthand =
        name == "$asserton" || name == "$assertoff" || name == "$assertkill";
    uint32_t shorthandAction = llvm::StringSwitch<uint32_t>(name)
                                   .Case("$asserton", 3)
                                   .Case("$assertoff", 4)
                                   .Case("$assertkill", 5)
                                   .Case("$assertpasson", 6)
                                   .Case("$assertpassoff", 7)
                                   .Case("$assertfailon", 8)
                                   .Case("$assertfailoff", 9)
                                   .Case("$assertnonvacuouson", 10)
                                   .Case("$assertvacuousoff", 11)
                                   .Default(0);
    bool shorthand = shorthandAction != 0;
    if (!shorthand && name != "$assertcontrol")
      return;
    SmallVector<Operation *> arguments = getChildren(call);
    uint32_t action = shorthandAction;
    bool dynamicAction = false;
    size_t actionArgument = 0;
    uint64_t assertionTypes = attemptShorthand ? 15 : 255;
    uint64_t directiveTypes = 7;
    bool dynamicAssertionTypes = false;
    bool dynamicDirectiveTypes = false;
    size_t assertionTypesArgument = 0;
    size_t directiveTypesArgument = 0;
    uint64_t levels = 0;
    bool dynamicLevels = false;
    size_t levelsArgument = 0;
    size_t firstSelector = 0;
    bool selectCurrentScope = false;
    if (shorthand) {
      if (!arguments.empty()) {
        if (arguments.front()->hasAttr("constant_value")) {
          std::optional<uint64_t> value =
              literalControlValue(arguments.front(), "levels");
          if (!value)
            return;
          levels = *value;
        } else {
          dynamicLevels = true;
          levelsArgument = 0;
        }
        firstSelector = 1;
        selectCurrentScope = arguments.size() == 1;
      }
    } else {
      if (arguments.empty()) {
        emitError(getSemanticLocation(call))
            << "$assertcontrol requires a control type";
        invalid = true;
        return;
      }
      std::optional<uint64_t> value;
      if (arguments[0]->hasAttr("constant_value")) {
        value = literalControlValue(arguments[0], "control type");
        if (!value)
          return;
        if (*value < 1 || *value > 11) {
          emitError(getSemanticLocation(arguments[0]))
              << "$assertcontrol control type must be in the range 1 through "
                 "11";
          invalid = true;
          return;
        }
        action = static_cast<uint32_t>(*value);
      } else {
        dynamicAction = true;
        actionArgument = 0;
      }
      if (arguments.size() >= 2 &&
          !isa<semantic::SVEmptyArgumentExpressionOp>(arguments[1])) {
        if (arguments[1]->hasAttr("constant_value")) {
          value = literalControlValue(arguments[1], "assertion-type mask");
          if (!value)
            return;
          assertionTypes = *value;
        } else {
          dynamicAssertionTypes = true;
          assertionTypesArgument = 1;
          assertionTypes = 255;
        }
      } else {
        assertionTypes = 255;
      }
      if (arguments.size() >= 3 &&
          !isa<semantic::SVEmptyArgumentExpressionOp>(arguments[2])) {
        if (arguments[2]->hasAttr("constant_value")) {
          value = literalControlValue(arguments[2], "directive-type mask");
          if (!value)
            return;
          directiveTypes = *value;
        } else {
          dynamicDirectiveTypes = true;
          directiveTypesArgument = 2;
          directiveTypes = 7;
        }
      }
      if (arguments.size() >= 4) {
        bool explicitLevels =
            !isa<semantic::SVEmptyArgumentExpressionOp>(arguments[3]);
        if (explicitLevels) {
          if (arguments[3]->hasAttr("constant_value")) {
            value = literalControlValue(arguments[3], "levels");
            if (!value)
              return;
            levels = *value;
          } else {
            dynamicLevels = true;
            levelsArgument = 3;
          }
        }
        firstSelector = 4;
        selectCurrentScope = explicitLevels && arguments.size() == 4;
      } else {
        firstSelector = arguments.size();
      }
    }
    if ((!dynamicAssertionTypes && (assertionTypes & ~UINT64_C(255)) != 0) ||
        (!dynamicDirectiveTypes && (directiveTypes & ~UINT64_C(7)) != 0)) {
      emitError(getSemanticLocation(call))
          << "assertion-control mask contains a value outside the assertion "
             "or directive types defined by IEEE 1800-2017 20.12";
      invalid = true;
      return;
    }
    // On, Off, and Kill do not affect expect statements. The remaining
    // controls do, so selecting an expect statement is rejected below until
    // executable expect support lands. Conversely, PassOn through VacuousOff
    // do not affect violation report types. Prune both statically known no-op
    // selections before building control targets or runtime queries.
    if (!dynamicAction && action >= 3 && action <= 5)
      assertionTypes &= ~UINT64_C(16);
    if (!dynamicAction && action >= 6 && action <= 11)
      assertionTypes &= ~UINT64_C(224);

    SmallVector<StringRef> selectors;
    for (Operation *argument : ArrayRef(arguments).drop_front(firstSelector)) {
      auto path = argument->getAttrOfType<StringAttr>("referenced_path");
      if (!path) {
        emitError(getSemanticLocation(argument))
            << "assertion-control selectors must be resolved hierarchy or "
               "assertion identifiers";
        invalid = true;
        return;
      }
      selectors.push_back(path.getValue());
    }
    if (selectCurrentScope) {
      auto scope = call->getAttrOfType<StringAttr>("system_scope_path");
      if (!scope || !instanceScopeDepths.contains(scope.getValue())) {
        emitError(getSemanticLocation(call))
            << "assertion-control levels-only form has no supported current "
               "module-instance scope";
        invalid = true;
        return;
      }
      selectors.push_back(scope.getValue());
    }
    for (StringRef selector : selectors) {
      bool assertion = llvm::any_of(assertionInventory,
                                    [&](const AssertionInventoryEntry &entry) {
                                      return entry.path == selector;
                                    });
      if (!assertion && !instanceScopeDepths.contains(selector)) {
        emitError(getSemanticLocation(call))
            << "assertion-control selector '" << selector
            << "' is not an assertion or supported module-instance scope";
        invalid = true;
        return;
      }
    }

    SmallVector<std::pair<int64_t, int64_t>> selectedTargets;
    SmallVector<std::pair<int64_t, int64_t>> selectedTypeMasks;
    SmallVector<std::pair<Operation *, uint64_t>> selectedAssertions;
    for (const AssertionInventoryEntry &entry : assertionInventory) {
      if ((entry.assertionType & assertionTypes) == 0 ||
          (entry.directiveType != 0 &&
           (entry.directiveType & directiveTypes) == 0))
        continue;
      bool selected = selectors.empty();
      // -1 denotes a target selected independently of the levels value. For
      // a hierarchy selector, retain the shallowest relative instance depth;
      // a run-time zero selects every descendant and a positive value selects
      // depths strictly below it, matching the fixed-level path below.
      int64_t selectedDepth = selectors.empty() ? -1 : INT64_MAX;
      for (StringRef selector : selectors) {
        if (entry.path == selector) {
          selected = true;
          selectedDepth = -1;
          break;
        }
        auto scope = instanceScopeDepths.find(selector);
        if (scope == instanceScopeDepths.end() ||
            entry.scopeDepth < scope->second ||
            !(entry.scope == selector ||
              (StringRef(entry.scope).starts_with(selector) &&
               StringRef(entry.scope)
                   .drop_front(selector.size())
                   .starts_with("."))))
          continue;
        uint64_t relativeDepth = entry.scopeDepth - scope->second;
        if (dynamicLevels) {
          selected = true;
          selectedDepth = std::min<int64_t>(
              selectedDepth, static_cast<int64_t>(relativeDepth));
        } else if (levels == 0 || relativeDepth < levels) {
          selected = true;
          selectedDepth = -1;
          break;
        }
      }
      if (!selected)
        continue;
      if (!entry.supported) {
        emitError(getSemanticLocation(call))
            << "assertion control selected expect statement '" << entry.path
            << "', which is not executable by assertion control yet";
        invalid = true;
        return;
      }
      selectedTargets.push_back(
          {static_cast<int64_t>(entry.id), selectedDepth});
      if (dynamicAssertionTypes || dynamicDirectiveTypes)
        selectedTypeMasks.push_back(
            {static_cast<int64_t>(entry.assertionType),
             static_cast<int64_t>(entry.directiveType)});
      selectedAssertions.push_back({entry.operation, entry.id});
    }
    SmallVector<int64_t> selectedIDs;
    SmallVector<int64_t> selectedDepths;
    SmallVector<int64_t> selectedAssertionTypes;
    SmallVector<int64_t> selectedDirectiveTypes;
    auto appendTarget = [&](int64_t id, int64_t depth, int64_t assertionType,
                            int64_t directiveType) {
      if (!selectedIDs.empty() && selectedIDs.back() == id) {
        selectedDepths.back() = std::min(selectedDepths.back(), depth);
        if (dynamicAssertionTypes || dynamicDirectiveTypes) {
          selectedAssertionTypes.back() |= assertionType;
          selectedDirectiveTypes.back() |= directiveType;
        }
        return;
      }
      selectedIDs.push_back(id);
      selectedDepths.push_back(depth);
      if (dynamicAssertionTypes || dynamicDirectiveTypes) {
        selectedAssertionTypes.push_back(assertionType);
        selectedDirectiveTypes.push_back(directiveType);
      }
    };
    if (dynamicAssertionTypes || dynamicDirectiveTypes) {
      SmallVector<size_t> selectedOrder(selectedTargets.size());
      std::iota(selectedOrder.begin(), selectedOrder.end(), 0);
      llvm::sort(selectedOrder, [&](size_t left, size_t right) {
        return selectedTargets[left] < selectedTargets[right];
      });
      for (size_t index : selectedOrder) {
        auto [id, depth] = selectedTargets[index];
        auto [assertionType, directiveType] = selectedTypeMasks[index];
        appendTarget(id, depth, assertionType, directiveType);
      }
    } else {
      llvm::sort(selectedTargets);
      for (auto [id, depth] : selectedTargets)
        appendTarget(id, depth, 0, 0);
    }
    if (dynamicAction)
      sim::set<sim::metadata::AssertionControlActionArgument>(
          call,
          IntegerAttr::get(IntegerType::get(context, 64), actionArgument));
    else
      sim::set<sim::metadata::AssertionControlAction>(
          call, IntegerAttr::get(IntegerType::get(context, 32), action));
    sim::set<sim::metadata::AssertionControlIds>(
        call, DenseI64ArrayAttr::get(context, selectedIDs));
    if (dynamicLevels) {
      sim::set<sim::metadata::AssertionControlLevelsArgument>(
          call,
          IntegerAttr::get(IntegerType::get(context, 64), levelsArgument));
      sim::set<sim::metadata::AssertionControlDepths>(
          call, DenseI64ArrayAttr::get(context, selectedDepths));
    }
    if (dynamicAssertionTypes) {
      sim::set<sim::metadata::AssertionControlAssertionTypesArgument>(
          call, IntegerAttr::get(IntegerType::get(context, 64),
                                 assertionTypesArgument));
      sim::set<sim::metadata::AssertionControlAssertionTypes>(
          call, DenseI64ArrayAttr::get(context, selectedAssertionTypes));
    }
    if (dynamicDirectiveTypes) {
      sim::set<sim::metadata::AssertionControlDirectiveTypesArgument>(
          call, IntegerAttr::get(IntegerType::get(context, 64),
                                 directiveTypesArgument));
      sim::set<sim::metadata::AssertionControlDirectiveTypes>(
          call, DenseI64ArrayAttr::get(context, selectedDirectiveTypes));
    }
    for (auto [target, id] : selectedAssertions) {
      sim::set<sim::metadata::AssertionControlTargetId>(
          target, IntegerAttr::get(IntegerType::get(context, 64), id));
      if (dynamicAction || (action >= 3 && action <= 5))
        sim::mark<sim::metadata::AssertionControlled>(target);
      if (dynamicAction || action == 5)
        sim::mark<sim::metadata::AssertionKillControlled>(target);
      if (dynamicAction || (action >= 6 && action <= 11))
        sim::mark<sim::metadata::AssertionActionControlled>(target);
    }
  });

  auto accumulateTimeScale = [&](Operation *source, StringRef kind) {
    auto timeUnit = source->getAttrOfType<IntegerAttr>("time_unit_fs");
    auto timePrecision =
        source->getAttrOfType<IntegerAttr>("time_precision_fs");
    if (static_cast<bool>(timeUnit) != static_cast<bool>(timePrecision)) {
      emitError(getSemanticLocation(source))
          << kind << " has an incomplete elaborated time scale";
      invalid = true;
      return;
    }
    if (!timeUnit)
      return;
    std::optional<uint64_t> unitFsValue = getUnsigned64(timeUnit);
    std::optional<uint64_t> precisionFsValue = getUnsigned64(timePrecision);
    if (!unitFsValue || !precisionFsValue) {
      emitError(getSemanticLocation(source))
          << "elaborated time scale does not fit an unsigned 64-bit value";
      invalid = true;
      return;
    }
    uint64_t unitFs = *unitFsValue;
    uint64_t precisionFs = *precisionFsValue;
    if (unitFs == 0 || precisionFs == 0 || unitFs < precisionFs ||
        unitFs % precisionFs != 0) {
      emitError(getSemanticLocation(source))
          << "invalid elaborated time scale " << unitFs << "fs/" << precisionFs
          << "fs";
      invalid = true;
      return;
    }
    designPrecisionFs = std::min(designPrecisionFs, precisionFs);
  };
  for (Operation *unit : sourceUnits) {
    if (auto assignment =
            dyn_cast<semantic::SVContinuousAssignSymbolOp>(unit)) {
      if (assignment.getUnsupportedDelay()) {
        emitError(getSemanticLocation(unit))
            << "continuous-assignment delays are not supported: "
            << *assignment.getUnsupportedDelay();
        invalid = true;
      }
    }
    if (auto primitive =
            dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
      if (primitive.getUnsupportedDelay()) {
        emitError(getSemanticLocation(unit))
            << "primitive delays are not supported: "
            << *primitive.getUnsupportedDelay();
        invalid = true;
      }
      if (auto udp = primitive->getAttrOfType<DictionaryAttr>(
              udpSemanticMetadataAttrName)) {
        auto sequential = udp.getAs<BoolAttr>("is_sequential");
        auto edgeSensitive = udp.getAs<BoolAttr>("is_edge_sensitive");
        if (!sequential || !edgeSensitive) {
          emitError(getSemanticLocation(unit))
              << "user-defined primitive is missing validated declaration "
                 "metadata";
          invalid = true;
        }
        if (auto delays = primitive.getDelayFs();
            delays && delays->size() > 2) {
          emitError(getSemanticLocation(unit))
              << "user-defined primitive delay must contain one or two values";
          invalid = true;
        }
        if (Operation *delay = getRuntimePropagationDelay(primitive))
          if (getChildren(delay).size() > 2) {
            emitError(getSemanticLocation(delay))
                << "user-defined primitive delay must contain one or two values";
            invalid = true;
          }
      }
    }
    // Synthetic code units do not carry an elaborated time scale. They must
    // not introduce a 1ns precision into a design whose actual declarations
    // use a different precision.
    accumulateTimeScale(unit, "code unit");
  }
  semanticRoot->walk<WalkOrder::PreOrder>(
      [&](semantic::SVInstanceBodySymbolOp body) {
        if (isCompileTimeOnlyInstanceMember(body))
          return;
        accumulateTimeScale(body, "simulation scope");
      });
  // IEEE 1800-2023 3.14.3: a precision declared where no elaborated scope
  // uses it, such as in the compilation unit or a package, still refines the
  // global precision that 1step and $root report.
  if (auto declared = semanticRoot->getAttrOfType<IntegerAttr>(
          declaredTimePrecisionAttrName)) {
    std::optional<uint64_t> precisionFs = getUnsigned64(declared);
    if (!precisionFs || *precisionFs == 0) {
      semanticRoot.emitError("invalid declared time precision");
      invalid = true;
    } else {
      designPrecisionFs = std::min(designPrecisionFs, *precisionFs);
    }
  }
  if (designPrecisionFs == std::numeric_limits<uint64_t>::max())
    designPrecisionFs = 1'000'000;
  if (designPrecisionFs >
      static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
    module.emitError("design time precision exceeds the simulation time ABI");
    signalPassFailure();
    return;
  }
  if (invalid) {
    signalPassFailure();
    return;
  }

  OpBuilder moduleBuilder(module.getBodyRegion());
  moduleBuilder.setInsertionPointToEnd(module.getBody());
  design = sim::SimDesignOp::create(
      moduleBuilder, module.getLoc(), "design",
      moduleBuilder.getI64IntegerAttr(designPrecisionFs),
      schedule::ComputeGraphAttr{});
  design.getBody().push_back(new Block());
  builder.setInsertionPointToStart(&design.getBody().front());

  // Design images name reflected objects by their authored spelling. The
  // frontend records it on each declaration whose compiler path has private
  // components (ClassPath.h).
  {
    DenseMap<StringAttr, StringAttr> recorded;
    SmallVector<NamedAttribute> displayPaths;
    semanticRoot->walk([&](SymbolOpInterface symbol) {
      auto display =
          symbol->getAttrOfType<StringAttr>("display_hierarchical_name");
      if (!display)
        return;
      auto path = symbol->getAttrOfType<StringAttr>("hierarchical_name");
      if (!path) {
        symbol->emitError("authored hierarchical name without a compiler path");
        invalid = true;
        return;
      }
      auto [entry, inserted] = recorded.try_emplace(path, display);
      if (inserted)
        displayPaths.emplace_back(path, display);
      else if (entry->second != display) {
        symbol->emitError("compiler path '")
            << path.getValue() << "' has two authored spellings";
        invalid = true;
      }
    });
    if (invalid) {
      design.erase();
      signalPassFailure();
      return;
    }
    sim::addDisplayPaths(design, displayPaths);
  }

  if (failed(materializeCovergroupDeclarations(
          semanticRoot, builder, validated.unusedEmbeddedCovergroupTypes))) {
    abort();
    return;
  }

  FailureOr<PreparedClassDeclarations> materializedClasses =
      materializeClassDeclarations(module, design, semanticRoot, builder,
                                   semanticSymbols,
                                   validated.unusedEmbeddedCovergroupTypes);
  if (failed(materializedClasses)) {
    abort();
    return;
  }
  classes = std::move(*materializedClasses);

  // Coverpoint expressions are evaluated from their semantic declarations at
  // each manual sample site rather than cloned into a prepared code unit.
  // Freeze instance-property descriptors on those declarations now, while
  // the semantic symbol table and flattened class layout are both available.
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    covergroup->walk([&](Operation *nested) {
      SymbolRefAttr reference;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
        reference = named.getReferencedSymbol();
      else if (auto member =
                   dyn_cast<semantic::SVMemberAccessExpressionOp>(nested))
        reference = member.getReferencedSymbol();
      if (!reference)
        return;
      auto symbol = semanticSymbols.find(reference.getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      auto property =
          dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static)
        return;
      if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property)) {
        sim::set<sim::metadata::ClassField>(nested, field);
        if (Type storageType =
                classes.covergroupFieldStorageTypes.lookup(property))
          cov::set<cov::FieldStorageType>(nested, TypeAttr::get(storageType));
      }
    });
  });

  FailureOr<PreparedScopeDeclarations> materializedScopes =
      materializeScopeDeclarations(semanticRoot, sourceUnits, designPrecisionFs,
                                   builder, semanticSymbols);
  if (failed(materializedScopes)) {
    abort();
    return;
  }
  scopes = std::move(*materializedScopes);

  FailureOr<PreparedPortAliases> analyzedPortAliases =
      analyzePortAliases(semanticRoot, semanticSymbols,
                         optimizeInputNets && !cov::get<cov::Metrics>(module) &&
                             !saif::has<saif::Output>(module));
  if (failed(analyzedPortAliases)) {
    abort();
    return;
  }
  portAliases = std::move(*analyzedPortAliases);
  auto &portConnections = portAliases.connections;

  // IEEE 1800-2017 6.6.8: an untyped interconnect acquires its executable
  // data/net type exclusively from the net ports it connects, and distinct
  // elements of an unpacked interconnect array may acquire distinct types.
  // Solve those structural type constraints before descriptor allocation.
  // Scalar interconnects become ordinary typed nets; fixed heterogeneous
  // aggregates become one typed descriptor per leaf and never exist as a
  // typeless runtime object.
  {
    struct InterconnectLeaf {
      semantic::SVNetSymbolOp owner;
      SmallVector<int64_t> indices;
      std::string path;
      Type candidate;
      sim::VPITypeSemanticsAttr candidateVPIType;
      SymbolRefAttr candidateNettype;
      IntegerAttr candidateTypeIdentity;
      std::optional<Location> candidateLocation;
    };
    SmallVector<InterconnectLeaf> leaves;
    llvm::StringMap<SmallVector<unsigned>> leavesByRoot;
    llvm::StringMap<semantic::SVNetSymbolOp> interconnects;
    llvm::StringMap<semantic::SVNetSymbolOp> netsByPath;

    auto containsUntyped = [&](Type type) {
      while (true) {
        if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type))
          type = array.getElementType();
        else if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type))
          type = array.getElementType();
        else
          break;
      }
      return isa<semantic::UntypedType>(type);
    };
    auto leafPath = [](StringRef root, ArrayRef<int64_t> indices) {
      std::string result = root.str();
      for (int64_t index : indices)
        result += (Twine("[") + Twine(index) + "]").str();
      return result;
    };
    std::function<LogicalResult(semantic::SVNetSymbolOp, Type,
                                SmallVector<int64_t> &)>
        enumerateLeaves;
    enumerateLeaves = [&](semantic::SVNetSymbolOp net, Type type,
                          SmallVector<int64_t> &indices) -> LogicalResult {
      if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
        int64_t index = array.getLeft();
        while (true) {
          indices.push_back(index);
          if (failed(enumerateLeaves(net, array.getElementType(), indices)))
            return failure();
          indices.pop_back();
          if (index == array.getRight())
            break;
          if (array.getLeft() < array.getRight()) {
            if (index == std::numeric_limits<int64_t>::max())
              return failure();
            ++index;
          } else {
            if (index == std::numeric_limits<int64_t>::min())
              return failure();
            --index;
          }
        }
        return success();
      }
      if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
        int64_t index = array.getLeft();
        while (true) {
          indices.push_back(index);
          if (failed(enumerateLeaves(net, array.getElementType(), indices)))
            return failure();
          indices.pop_back();
          if (index == array.getRight())
            break;
          if (array.getLeft() < array.getRight()) {
            if (index == std::numeric_limits<int64_t>::max())
              return failure();
            ++index;
          } else {
            if (index == std::numeric_limits<int64_t>::min())
              return failure();
            --index;
          }
        }
        return success();
      }
      if (!isa<semantic::UntypedType>(type))
        return failure();
      StringRef root = getHierarchyName(net);
      unsigned id = leaves.size();
      InterconnectLeaf leaf;
      leaf.owner = net;
      leaf.indices = indices;
      leaf.path = leafPath(root, indices);
      leaves.push_back(std::move(leaf));
      leavesByRoot[root].push_back(id);
      return success();
    };

    semanticRoot->walk([&](semantic::SVNetSymbolOp net) {
      netsByPath[getHierarchyName(net)] = net;
      std::optional<Type> semanticType = net.getSemanticType();
      if (net.getNetKind() == semantic::SVNetKind::Interconnect &&
          semanticType && containsUntyped(*semanticType)) {
        StringRef path = getHierarchyName(net);
        interconnects[path] = net;
        SmallVector<int64_t> indices;
        if (failed(enumerateLeaves(net, *semanticType, indices))) {
          emitError(getSemanticLocation(net))
              << "interconnect has a non-fixed or malformed typeless shape";
          invalid = true;
        }
      }
    });

    SmallVector<unsigned> parents;
    parents.reserve(leaves.size());
    for (unsigned id = 0; id != leaves.size(); ++id)
      parents.push_back(id);
    std::function<unsigned(unsigned)> find = [&](unsigned id) -> unsigned {
      if (parents[id] == id)
        return id;
      return parents[id] = find(parents[id]);
    };
    auto join = [&](unsigned lhs, unsigned rhs) {
      lhs = find(lhs);
      rhs = find(rhs);
      if (lhs != rhs)
        parents[std::max(lhs, rhs)] = std::min(lhs, rhs);
    };
    auto parseKnownIndex =
        [&](Operation *expression) -> std::optional<int64_t> {
      std::optional<StringRef> spelling =
          getElaboratedConstantSpelling(expression);
      if (!spelling)
        return std::nullopt;
      FailureOr<ParsedConstant> parsed =
          parseSVInteger(*spelling, 64, getSemanticLocation(expression));
      if (failed(parsed) || !parsed->unknown.isZero() ||
          !parsed->value.isSignedIntN(64))
        return std::nullopt;
      return parsed->value.getSExtValue();
    };
    struct InterconnectReference {
      std::string root;
      SmallVector<int64_t> indices;
    };
    std::function<std::optional<InterconnectReference>(Operation *)>
        getInterconnectReference;
    getInterconnectReference =
        [&](Operation *expression) -> std::optional<InterconnectReference> {
      if (!expression)
        return std::nullopt;
      StringRef path;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
        path = named.getReferencedPath();
      else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                       expression))
        path = hierarchical.getReferencedPath();
      if (!path.empty() && leavesByRoot.contains(path))
        return InterconnectReference{path.str(), {}};
      SmallVector<Operation *> children = getChildren(expression);
      if (isa<semantic::SVConversionExpressionOp>(expression) &&
          children.size() == 1)
        return getInterconnectReference(children.front());
      if (!isa<semantic::SVElementSelectExpressionOp>(expression) ||
          children.size() != 2)
        return std::nullopt;
      std::optional<InterconnectReference> base =
          getInterconnectReference(children.front());
      std::optional<int64_t> index = parseKnownIndex(children[1]);
      if (!base || !index)
        return std::nullopt;
      base->indices.push_back(*index);
      return base;
    };
    auto referencedLeaves = [&](Operation *expression) {
      SmallVector<unsigned> result;
      std::optional<InterconnectReference> reference =
          getInterconnectReference(expression);
      if (!reference)
        return result;
      auto found = leavesByRoot.find(reference->root);
      if (found == leavesByRoot.end())
        return result;
      for (unsigned id : found->second)
        if (leaves[id].indices.size() >= reference->indices.size() &&
            llvm::equal(reference->indices,
                        ArrayRef(leaves[id].indices)
                            .take_front(reference->indices.size())))
          result.push_back(id);
      return result;
    };
    std::function<void(Type, size_t, SmallVectorImpl<Type> &)>
        flattenFormalType;
    flattenFormalType = [&](Type type, size_t dimensions,
                            SmallVectorImpl<Type> &result) {
      if (dimensions == 0) {
        result.push_back(type);
        return;
      }
      if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
        uint64_t count =
            array.getLeft() >= array.getRight()
                ? uint64_t(array.getLeft()) - uint64_t(array.getRight()) + 1
                : uint64_t(array.getRight()) - uint64_t(array.getLeft()) + 1;
        for (uint64_t index = 0; index != count; ++index)
          flattenFormalType(array.getElementType(), dimensions - 1, result);
        return;
      }
      if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
        uint64_t count =
            array.getLeft() >= array.getRight()
                ? uint64_t(array.getLeft()) - uint64_t(array.getRight()) + 1
                : uint64_t(array.getRight()) - uint64_t(array.getLeft()) + 1;
        for (uint64_t index = 0; index != count; ++index)
          flattenFormalType(array.getElementType(), dimensions - 1, result);
        return;
      }
    };
    auto assignCandidate = [&](unsigned id, Type candidate,
                               sim::VPITypeSemanticsAttr candidateVPIType,
                               SymbolRefAttr candidateNettype,
                               IntegerAttr candidateTypeIdentity,
                               Location location) {
      if (containsUntyped(candidate))
        return;
      if (!leaves[id].candidate) {
        leaves[id].candidate = candidate;
        leaves[id].candidateVPIType = candidateVPIType;
        leaves[id].candidateNettype = candidateNettype;
        leaves[id].candidateTypeIdentity = candidateTypeIdentity;
        leaves[id].candidateLocation = location;
        return;
      }
      FailureOr<Type> previous = normalizeSemanticType(
          leaves[id].candidate, *leaves[id].candidateLocation, module);
      FailureOr<Type> next = normalizeSemanticType(candidate, location, module);
      if (failed(previous) || failed(next) || *previous != *next) {
        emitError(location) << "interconnect leaf '" << leaves[id].path
                            << "' has incompatible connected net-port types";
        invalid = true;
        return;
      }
      auto conflict = [&](Attribute previous, Attribute next,
                          StringRef description) {
        if (previous && next && previous != next) {
          emitError(location) << "interconnect leaf '" << leaves[id].path
                              << "' has incompatible connected " << description;
          invalid = true;
          return true;
        }
        return false;
      };
      if (conflict(leaves[id].candidateVPIType, candidateVPIType,
                   "VPI types") ||
          conflict(leaves[id].candidateNettype, candidateNettype,
                   "nettype declarations") ||
          conflict(leaves[id].candidateTypeIdentity, candidateTypeIdentity,
                   "source type identities"))
        return;
      if (!leaves[id].candidateVPIType)
        leaves[id].candidateVPIType = candidateVPIType;
      if (!leaves[id].candidateNettype)
        leaves[id].candidateNettype = candidateNettype;
      if (!leaves[id].candidateTypeIdentity)
        leaves[id].candidateTypeIdentity = candidateTypeIdentity;
    };

    for (semantic::SVPortConnectionOp connection : portConnections) {
      Operation *actual = getPortActualLValue(connection);
      SmallVector<unsigned> actualLeaves = referencedLeaves(actual);
      StringRef internalPath =
          connection.getInternalPath().value_or(StringRef{});
      SmallVector<unsigned> internalLeaves;
      if (Operation *internal = getSingleRegionRoot(connection.getInternal()))
        internalLeaves = referencedLeaves(internal);
      else if (auto found = leavesByRoot.find(internalPath);
               found != leavesByRoot.end())
        internalLeaves = found->second;

      if (!actualLeaves.empty() && !internalLeaves.empty()) {
        if (actualLeaves.size() != internalLeaves.size()) {
          emitError(getSemanticLocation(connection))
              << "interconnect port association has incompatible fixed "
                 "leaf counts";
          invalid = true;
        } else {
          for (auto [actualLeaf, internalLeaf] :
               llvm::zip(actualLeaves, internalLeaves))
            join(actualLeaf, internalLeaf);
        }
      }

      if (!actualLeaves.empty()) {
        std::optional<InterconnectReference> actualReference =
            getInterconnectReference(actual);
        size_t dimensionsToPeel = 0;
        if (actualReference && !actualLeaves.empty() &&
            actualReference->indices.size() <=
                leaves[actualLeaves.front()].indices.size())
          dimensionsToPeel = leaves[actualLeaves.front()].indices.size() -
                             actualReference->indices.size();
        SmallVector<Type> formalLeaves;
        flattenFormalType(connection.getFormalType(), dimensionsToPeel,
                          formalLeaves);
        if (!llvm::any_of(formalLeaves, containsUntyped)) {
          FailureOr<sim::VPITypeSemanticsAttr> formalVPIType =
              makeVPITypeSemantics(connection.getFormalType(),
                                   getSemanticLocation(connection),
                                   connection->getAttrOfType<ArrayAttr>(
                                       vpiTypedefLayersAttrName),
                                   connection);
          if (failed(formalVPIType)) {
            invalid = true;
            continue;
          }
          sim::VPITypeSemanticsAttr leafVPIType = *formalVPIType;
          Type leafType = connection.getFormalType();
          bool malformedFormal = false;
          for (size_t dimension = 0; dimension != dimensionsToPeel;
               ++dimension) {
            if (!isa<semantic::RangedUnpackedArrayType,
                     semantic::RangedPackedArrayType>(leafType)) {
              malformedFormal = true;
              break;
            }
            if (leafVPIType.getChildren().size() != 1) {
              emitError(getSemanticLocation(connection))
                  << "interconnect formal has malformed VPI array semantics";
              invalid = true;
              malformedFormal = true;
              break;
            }
            leafVPIType =
                cast<sim::VPITypeSemanticsAttr>(leafVPIType.getChildren()[0]);
            if (auto array =
                    dyn_cast<semantic::RangedUnpackedArrayType>(leafType))
              leafType = array.getElementType();
            else
              leafType = cast<semantic::RangedPackedArrayType>(leafType)
                             .getElementType();
          }
          if (malformedFormal)
            continue;
          SymbolRefAttr formalNettype;
          IntegerAttr formalTypeIdentity;
          if (auto internalPath = connection.getInternalPath()) {
            auto found = netsByPath.find(*internalPath);
            if (found != netsByPath.end()) {
              formalNettype = found->second.getNettypeSymbolAttr();
              formalTypeIdentity = found->second->getAttrOfType<IntegerAttr>(
                  vpiSourceTypeIdentityAttrName);
            }
          }
          if (formalLeaves.size() != actualLeaves.size()) {
            emitError(getSemanticLocation(connection))
                << "interconnect port association has incompatible typed "
                   "leaf counts";
            invalid = true;
          } else {
            for (auto [actualLeaf, type] :
                 llvm::zip(actualLeaves, formalLeaves))
              assignCandidate(actualLeaf, type, leafVPIType, formalNettype,
                              formalTypeIdentity,
                              getSemanticLocation(connection));
          }
        }
      }
    }

    // Move every candidate to its connected-component root and reject
    // conflicting types before publishing the result back to individual
    // leaves.
    for (unsigned id = 0; id != leaves.size(); ++id) {
      unsigned root = find(id);
      if (id == root || !leaves[id].candidate)
        continue;
      assignCandidate(root, leaves[id].candidate, leaves[id].candidateVPIType,
                      leaves[id].candidateNettype,
                      leaves[id].candidateTypeIdentity,
                      *leaves[id].candidateLocation);
    }
    for (unsigned id = 0; id != leaves.size(); ++id) {
      unsigned root = find(id);
      if (!leaves[root].candidate) {
        emitError(getSemanticLocation(leaves[id].owner))
            << "interconnect leaf '" << leaves[id].path
            << "' has no typed net-port connection";
        invalid = true;
        continue;
      }
      leaves[id].candidate = leaves[root].candidate;
      leaves[id].candidateVPIType = leaves[root].candidateVPIType;
      leaves[id].candidateNettype = leaves[root].candidateNettype;
      leaves[id].candidateTypeIdentity = leaves[root].candidateTypeIdentity;
      leaves[id].candidateLocation = leaves[root].candidateLocation;
    }
    // Publishing below assumes every leaf acquired a type.
    if (invalid)
      return abort();

    // Scalar interconnects use the ordinary descriptor path. Aggregate
    // interconnects retain their typeless declaration shape and carry a
    // compact, declaration-ordered leaf inventory for topology lowering.
    for (auto &entry : interconnects) {
      semantic::SVNetSymbolOp net = entry.second;
      auto foundLeaves = leavesByRoot.find(entry.getKey());
      if (foundLeaves == leavesByRoot.end())
        continue;
      ArrayRef<unsigned> ids = foundLeaves->second;
      if (ids.size() == 1 && leaves[ids.front()].indices.empty()) {
        net->setAttr("semantic_type",
                     TypeAttr::get(leaves[ids.front()].candidate));
        sim::set<sim::metadata::InterconnectVpiType>(
            net, leaves[ids.front()].candidateVPIType);
        if (leaves[ids.front()].candidateNettype)
          sim::set<sim::metadata::InterconnectNettype>(
              net, leaves[ids.front()].candidateNettype);
        if (leaves[ids.front()].candidateTypeIdentity)
          net->setAttr(vpiSourceTypeIdentityAttrName,
                       leaves[ids.front()].candidateTypeIdentity);
        continue;
      }
      SmallVector<Attribute> definitions;
      definitions.reserve(ids.size());
      for (unsigned id : ids)
        definitions.push_back(sim::InterconnectLeafAttr::get(
            context, builder.getStringAttr(leaves[id].path),
            builder.getDenseI64ArrayAttr(leaves[id].indices),
            leaves[id].candidate, leaves[id].candidateVPIType,
            leaves[id].candidateNettype, leaves[id].candidateTypeIdentity));
      sim::set<sim::metadata::InterconnectLeaves>(
          net, builder.getArrayAttr(definitions));
    }

    // Freeze a direct descriptor identity and executable type on every fully
    // selected leaf expression. Unit capture and lowering can then bypass the
    // deliberately typeless aggregate root.
    semanticRoot->walk([&](semantic::SVElementSelectExpressionOp select) {
      SmallVector<unsigned> ids = referencedLeaves(select);
      if (ids.size() != 1 ||
          leaves[ids.front()].indices.size() !=
              getInterconnectReference(select)->indices.size())
        return;
      InterconnectLeaf &leaf = leaves[ids.front()];
      sim::set<sim::metadata::InterconnectLeafPath>(
          select, builder.getStringAttr(leaf.path));
      select->setAttr("semantic_type", TypeAttr::get(leaf.candidate));
    });
    for (semantic::SVPortConnectionOp connection : portConnections) {
      Operation *actual = getPortActualLValue(connection);
      SmallVector<unsigned> ids = referencedLeaves(actual);
      if (ids.size() != 1)
        continue;
      Type type = leaves[ids.front()].candidate;
      connection.getActual().walk([&](semantic::SVAssignmentExpressionOp op) {
        auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
        if (semanticType && isa<semantic::UntypedType>(semanticType.getValue()))
          op->setAttr("semantic_type", TypeAttr::get(type));
      });
    }
  }
  if (invalid)
    return abort();

  FailureOr<llvm::StringMap<DescriptorInfo>> preparedDescriptors =
      materializeDesignDescriptors(
          module, design, semanticRoot, portAliases, scopes, classes,
          designPrecisionFs, preserveVPIMethodBindings, preserveVPIBoxBindings,
          scopedDeclarations, assertions, primitiveTerminals, builder);
  if (failed(preparedDescriptors))
    return abort();
  descriptors = std::move(*preparedDescriptors);

  if (failed(materializeRandomConstraintTemplates(
          design, classes, semanticSymbols, descriptors)))
    return abort();

  // A static randc property shares one cycle across every object. Its source
  // value already has class-wide storage; materialize compiler-owned cycle
  // words and the managed domain beside it instead of per-instance fields.
  // These descriptors participate in the ordinary capture ABI, so native and
  // bytecode execution retain exactly the same persistent cycle state.
  for (const auto &entry : descriptors)
    if (entry.second.kind == DescriptorInfo::Kind::Storage) {
      if (entry.second.id == UINT64_MAX) {
        emitError(module.getLoc())
            << "static randc state exceeds the storage descriptor space";
        return abort();
      }
      nextStorageId = std::max(nextStorageId, entry.second.id + 1);
    }
  // Nonconstant declaration initializers must execute exactly once. Retain
  // their result only for variables reached by sampled-value expressions;
  // unrelated static state acquires no extra storage or initialization work.
  semanticRoot.walk([&](semantic::SVCallExpressionOp call) {
    if (call.getSdfRuntimeAttr())
      runtimeSDFCalls.push_back(call);
    StringRef name = call.getCalleeName();
    if (name != "$past" && name != "$rose" && name != "$fell" &&
        name != "$stable" && name != "$changed" &&
        !isGlobalPastSampledFunction(name))
      return;
    call.walk([&](semantic::SVNamedValueExpressionOp named) {
      auto symbol =
          semanticSymbols.find(named.getReferencedSymbol().getLeafReference());
      if (symbol == semanticSymbols.end() ||
          sampleDefaultSnapshots.count(symbol->second))
        return;
      Operation *source = symbol->second;
      auto variable = dyn_cast<semantic::SVVariableSymbolOp>(source);
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(source);
      if ((!variable ||
           variable.getLifetime() != semantic::SVVariableLifetime::Static) &&
          (!property ||
           property.getLifetime() != semantic::SVVariableLifetime::Static))
        return;
      auto initializer = getChildren(source);
      auto found = descriptors.find(getHierarchyName(source));
      if (found == descriptors.end() ||
          found->second.kind != DescriptorInfo::Kind::Storage)
        return;
      if (initializer.empty() ||
          (sim::getPackedWidth(found->second.type) && initializer.size() == 1 &&
           getConstantSpelling(initializer.front())))
        return;
      DescriptorInfo snapshot = found->second;
      if (nextStorageId == UINT64_MAX) {
        emitError(getSemanticLocation(source))
            << "sample default storage exceeds descriptor space";
        invalid = true;
        return;
      }
      std::string path = (getHierarchyName(source) + ".$sample_default").str();
      if (descriptors.count(path)) {
        emitError(getSemanticLocation(source))
            << "sample default storage conflicts with design object";
        invalid = true;
        return;
      }
      snapshot.id = nextStorageId++;
      snapshot.vpiType = {};
      descriptors[path] = snapshot;
      sampleDefaultSnapshots[source] = snapshot.id;
      sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(source), snapshot.id, snapshot.scopeId,
          snapshot.type, sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_sample_default"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    });
  });
  if (invalid)
    return abort();
  // IEEE 1800-2023 16.4.1-16.4.2: pending deferred assertion reports belong
  // to the executing process, and its flush points discard them. A generated
  // schedule resumes a process without the runtime seeing it, so a procedure
  // with a deferred assertion advances a private epoch at each flush point;
  // a report matures only while the epoch it captured is current.
  // Unique, unique0 and priority violation reports follow the same queue and
  // flush points (12.4.2.1).
  llvm::DenseMap<Operation *, uint64_t> deferredEpochs;
  semanticRoot.walk([&](Operation *statement) {
    if (invalid)
      return;
    auto immediate =
        dyn_cast<semantic::SVImmediateAssertionStatementOp>(statement);
    semantic::SVUniquePriorityCheck check =
        semantic::SVUniquePriorityCheck::None;
    if (auto conditional =
            dyn_cast<semantic::SVConditionalStatementOp>(statement))
      check = conditional.getCheckKind();
    else if (auto caseStatement =
                 dyn_cast<semantic::SVCaseStatementOp>(statement))
      check = caseStatement.getCheckKind();
    else if (auto pattern =
                 dyn_cast<semantic::SVPatternCaseStatementOp>(statement))
      check = pattern.getCheckKind();
    if (!(immediate && immediate.getIsDeferred()) &&
        check == semantic::SVUniquePriorityCheck::None)
      return;
    auto procedure =
        statement->getParentOfType<semantic::SVProceduralBlockSymbolOp>();
    auto node = procedure ? procedure->getAttrOfType<IntegerAttr>("node_id")
                          : IntegerAttr{};
    if (!node)
      return;
    auto [entry, inserted] = deferredEpochs.try_emplace(procedure, 0);
    if (inserted) {
      std::string path = (getHierarchyName(procedure) + ".$deferred_epoch_" +
                          Twine(node.getValue().getZExtValue()))
                             .str();
      if (descriptors.count(path) || nextStorageId == UINT64_MAX) {
        emitError(getSemanticLocation(procedure))
            << "deferred assertion epoch has no unique storage";
        invalid = true;
        return;
      }
      Type type = builder.getI32Type();
      DescriptorInfo epoch{DescriptorInfo::Kind::Storage, nextStorageId++,
                           getScopeId(procedure), type,
                           sim::NetResolutionKind::Wire};
      epoch.rootType = type;
      descriptors[path] = epoch;
      entry->second = epoch.id;
      sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(procedure), epoch.id, epoch.scopeId,
          type, sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_deferred_epoch"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    }
    sim::set<sim::metadata::DeferredEpochStorage>(
        statement, builder.getI64IntegerAttr(entry->second));
  });
  if (invalid)
    return abort();
  Type i64 = builder.getI64Type();
  for (semantic::SVClassTypeOp classType : classSources)
    for (Operation *member : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
      if (!property ||
          property.getLifetime() != semantic::SVVariableLifetime::Static ||
          property.getRandMode() != semantic::SVRandMode::RandC)
        continue;
      StringRef propertyPath = getHierarchyName(property);
      auto source = descriptors.find(propertyPath);
      if (source == descriptors.end() ||
          source->second.kind != DescriptorInfo::Kind::Storage) {
        emitError(getSemanticLocation(property))
            << "static randc property has no class-wide storage descriptor";
        return abort();
      }
      if (nextStorageId > UINT64_MAX - 3) {
        emitError(getSemanticLocation(property))
            << "static randc state exceeds the storage descriptor space";
        return abort();
      }
      std::string keyPath = (propertyPath + ".$randc_key").str();
      std::string positionPath = (propertyPath + ".$randc_position").str();
      std::string domainPath = (propertyPath + ".$randc_domain").str();
      if (descriptors.count(keyPath) || descriptors.count(positionPath) ||
          descriptors.count(domainPath)) {
        emitError(getSemanticLocation(property))
            << "static randc state conflicts with an existing design object";
        return abort();
      }
      uint64_t scopeId = source->second.scopeId;
      Type valueType = source->second.type;
      auto addState = [&](StringRef path, StringRef debugName, Type type) {
        uint64_t id = nextStorageId++;
        DescriptorInfo descriptor{DescriptorInfo::Kind::Storage, id, scopeId,
                                  type, sim::NetResolutionKind::Wire};
        descriptor.rootType = type;
        descriptors[path] = descriptor;
        sim::SimStorageDeclOp::create(builder, getSemanticLocation(property),
                                      id, scopeId, type, sim::Lifetime::Design,
                                      builder.getStringAttr(path),
                                      builder.getStringAttr(debugName),
                                      schedule::ComputeObservabilityKindAttr{},
                                      sim::VPITypeSemanticsAttr{});
      };
      Type wordState = getRandomCyclicStateType(valueType, i64);
      addState(keyPath, "__talos_static_randc_key", wordState);
      addState(positionPath, "__talos_static_randc_position", wordState);
      addState(
          domainPath, "__talos_static_randc_domain",
          getRandomCyclicStateType(valueType, sim::StringType::get(context)));
      staticRandCStatePaths[property] = {
          std::move(keyPath), std::move(positionPath), std::move(domainPath)};
    }

  for (semantic::SVClassTypeOp classType : classSources)
    for (Operation *child : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(child);
      if (!property ||
          property.getLifetime() != semantic::SVVariableLifetime::Static)
        continue;
      auto members = sim::get<sim::metadata::RandomStructMembers>(property);
      if (!members)
        continue;
      auto source = descriptors.find(getHierarchyName(property));
      if (source == descriptors.end() ||
          source->second.kind != DescriptorInfo::Kind::Storage) {
        emitError(getSemanticLocation(property))
            << "static random structure has no class-wide storage descriptor";
        return abort();
      }
      uint64_t scopeId = source->second.scopeId;
      SmallVector<Attribute> updated;
      for (auto [index, member] :
           llvm::enumerate(members.getAsRange<sim::RandomStructMemberAttr>())) {
        sim::RandomCycleStateAttr cycle = member.getCycle();
        if (member.getIsRandC()) {
          Type valueType = member.getType();
          if (nextStorageId > UINT64_MAX - 3) {
            emitError(getSemanticLocation(property))
                << "static structure member cyclic state exceeds the storage "
                   "descriptor space";
            return abort();
          }
          auto addState = [&, &index = index](StringRef suffix,
                                              Type type) -> StringAttr {
            std::string path = (llvm::Twine(getHierarchyName(property)) +
                                ".$rand_member_" + llvm::Twine(index) + suffix)
                                   .str();
            uint64_t id = nextStorageId++;
            descriptors[path] = {DescriptorInfo::Kind::Storage, id, scopeId,
                                 type, sim::NetResolutionKind::Wire};
            descriptors[path].rootType = type;
            sim::SimStorageDeclOp::create(
                builder, getSemanticLocation(property), id, scopeId, type,
                sim::Lifetime::Design, builder.getStringAttr(path),
                builder.getStringAttr("__talos_static_member_randc_state"),
                schedule::ComputeObservabilityKindAttr{},
                sim::VPITypeSemanticsAttr{});
            return builder.getStringAttr(path);
          };
          Type wordState = getRandomCyclicStateType(valueType, i64);
          StringAttr key = addState("_key", wordState);
          StringAttr position = addState("_position", wordState);
          StringAttr domain = addState(
              "_domain", getRandomCyclicStateType(
                             valueType, sim::StringType::get(context)));
          cycle =
              sim::RandomCycleStateAttr::get(context, key, position, domain);
        }
        updated.push_back(sim::RandomStructMemberAttr::get(
            context, member.getPath(), member.getSemanticType(),
            member.getType(), member.getIsRandC(), member.getModeIndex(), cycle,
            member.getElementModeField(), member.getElementModeStorage()));
      }
      sim::set<sim::metadata::RandomStructMembers>(
          property, builder.getArrayAttr(updated));
    }

  // IEEE 1800-2023 31.9.4: without negative timing checks, and for a check with
  // no negative limit, the delayed reference and data signals are copies of the
  // originals. Those of a negative check already have drivers (31.9.1).
  SmallVector<semantic::SVSystemTimingCheckSymbolOp> delayedSignalCopies;
  negativeChecksEnabled =
      !sim::has<sim::metadata::NoNegativeTimingChecks>(module);
  if (rareFeatures.timingChecks)
    semanticRoot->walk([&](semantic::SVSystemTimingCheckSymbolOp check) {
      bool negative = check->hasAttr("talos.negative_timing_check");
      if (negative && !negativeChecksEnabled) {
        // The checks are off: a negative limit then bounds nothing (31.9.4).
        if (auto times = check->getAttrOfType<DenseI64ArrayAttr>(
                "timing_check_arg_time_fs")) {
          SmallVector<int64_t> clamped(times.asArrayRef());
          for (int64_t &time : clamped)
            time = std::max<int64_t>(time, 0);
          check->setAttr("timing_check_arg_time_fs",
                         builder.getDenseI64ArrayAttr(clamped));
        }
        check->removeAttr("talos.negative_timing_check");
        negative = false;
      }
      if (check->hasAttr("talos.delayed_signal_args"))
        delayedSignalCopies.push_back(check);
    });
  if (invalid)
    return abort();

  FailureOr<ContinuousDriverMap> preparedNetTopology =
      materializeNetTopology(sourceUnits, portAliases, delayedSignalCopies,
                             semanticSymbols, descriptors, scopes, builder);
  if (failed(preparedNetTopology))
    return abort();
  continuousDrivers = std::move(*preparedNetTopology);

  // Source terminal occurrences survive net collapsing and paired-bank driver
  // planning. Bind only a complete scalar contribution; no ordinal or display
  // path is used to infer which physical driver belongs to an output.
  llvm::DenseMap<Operation *, SmallVector<const DriverInfo *>> terminalDrivers;
  for (const auto &entry : continuousDrivers)
    for (const DriverInfo &driver : entry.second)
      if (driver.primitiveTerminalSource)
        terminalDrivers[driver.primitiveTerminalSource].push_back(&driver);
  SmallVector<std::pair<Operation *, FlatSymbolRefAttr>> terminalOrder(
      primitiveTerminals.begin(), primitiveTerminals.end());
  llvm::sort(terminalOrder, [](const auto &left, const auto &right) {
    return left.second.getValue() < right.second.getValue();
  });
  for (const auto &terminal : terminalOrder) {
    auto found = terminalDrivers.find(terminal.first);
    if (found == terminalDrivers.end())
      continue;
    auto &drivers = found->second;
    if (drivers.empty() || drivers.size() > 2 ||
        drivers.front()->drivenWidth != 1 ||
        drivers.front()->drivenLow > UINT32_MAX)
      continue;
    const DriverInfo *low = drivers.front(), *high = nullptr;
    if (drivers.size() == 2) {
      if (low->strengthBank == 1)
        std::swap(drivers[0], drivers[1]);
      low = drivers[0];
      high = drivers[1];
      if (low->strengthBank != 0 || high->strengthBank != 1 ||
          high->drivenLow != low->drivenLow || high->drivenWidth != 1)
        continue;
    } else if (low->strengthBank)
      continue;
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToEnd(&design.getBody().front());
    sim::SimVPITerminalDriverBindingOp::create(
        builder, getSemanticLocation(terminal.first), terminal.second,
        builder.getI64IntegerAttr(low->descriptor.id),
        high ? builder.getI64IntegerAttr(high->descriptor.id) : IntegerAttr{},
        builder.getI64IntegerAttr(low->drivenLow));
  }

  // IEEE 1800-2017 Clause 30 module paths delay changes produced by a path's
  // source before publishing them at its destination. Unconditional paths
  // with one effective tuple are exactly an inertial delay on the already
  // isolated continuous driver. Conditional and overlapping paths instead
  // freeze a small rule set that lowering expands into straight-line selects;
  // the scheduler never interprets or scans a path table.
  struct PulseStyleRange {
    uint64_t low;
    uint64_t width;
    int32_t kind;
  };
  llvm::DenseMap<Operation *, llvm::StringMap<SmallVector<PulseStyleRange, 2>>>
      pulseStyles;
  semanticRoot->walk([&](semantic::SVPulseStyleSymbolOp style) {
    auto kind = style->getAttrOfType<IntegerAttr>("pulse_style_kind");
    auto terminals = style->getAttrOfType<ArrayAttr>("pulse_style_terminals");
    if (!kind || kind.getInt() < 0 || kind.getInt() > 3 || !terminals) {
      emitError(getSemanticLocation(style))
          << "specify pulse control has malformed frozen terminal data";
      invalid = true;
      return;
    }
    for (Attribute attr : terminals) {
      auto terminal = dyn_cast<DictionaryAttr>(attr);
      auto path = terminal ? terminal.getAs<StringAttr>("path") : StringAttr{};
      auto low = terminal ? terminal.getAs<IntegerAttr>("low") : IntegerAttr{};
      auto width =
          terminal ? terminal.getAs<IntegerAttr>("width") : IntegerAttr{};
      if (!path || !low || low.getInt() < 0 || !width || width.getInt() <= 0) {
        emitError(getSemanticLocation(style))
            << "specify pulse control has malformed frozen terminal data";
        invalid = true;
        return;
      }
      pulseStyles[style->getParentOp()][path.getValue()].push_back(
          {static_cast<uint64_t>(low.getInt()),
           static_cast<uint64_t>(width.getInt()),
           static_cast<int32_t>(kind.getInt())});
    }
  });

  // IEEE 1800-2017 30.7.1: a path-specific PATHPULSE$ overrides the
  // module-wide value; either overrides the default limits inherited from the
  // path delay. SDF gets the final precedence later under 30.7.3 and 32.5.
  struct PathPulseLimit {
    StringRef source;
    StringRef destination;
    int64_t reject;
    int64_t error;
    DenseI64ArrayAttr corners;
    bool invariant;
    bool exactTerminals;

    AuthoredPulseSeed atCorner(unsigned corner) const {
      if (invariant)
        return {reject, error};
      if (!corners)
        return {};
      auto known = [](int64_t value) -> std::optional<int64_t> {
        return value < 0 ? std::nullopt : std::optional(value);
      };
      auto values = corners.asArrayRef();
      return {known(values[corner * 2]), known(values[corner * 2 + 1])};
    }
  };
  auto pulseOwner = [](Operation *operation) -> Operation * {
    if (auto instance =
            operation->getParentOfType<semantic::SVInstanceBodySymbolOp>())
      return instance.getOperation();
    return operation->getParentOp();
  };
  llvm::DenseMap<Operation *, SmallVector<PathPulseLimit, 2>> pathPulseLimits;
  semanticRoot->walk([&](semantic::SVSpecparamSymbolOp specparam) {
    auto name = specparam->getAttrOfType<StringAttr>("path_pulse_name");
    auto reject = specparam->getAttrOfType<IntegerAttr>("path_pulse_reject_fs");
    auto error = specparam->getAttrOfType<IntegerAttr>("path_pulse_error_fs");
    if (!name ||
        isa<semantic::SVInstanceBodySymbolOp>(specparam->getParentOp()))
      return;
    if (!reject || reject.getInt() < 0 || !error || error.getInt() < 0 ||
        error.getInt() < reject.getInt()) {
      emitError(getSemanticLocation(specparam))
          << "PATHPULSE$ reject and error limits must be static, nonnegative, "
             "and ordered";
      invalid = true;
      return;
    }
    StringRef suffix = name.getValue();
    if (!suffix.consume_front("PATHPULSE$")) {
      specparam.emitError("malformed PATHPULSE$ declaration");
      invalid = true;
      return;
    }
    auto corners =
        specparam->getAttrOfType<DenseI64ArrayAttr>("path_pulse_corners_fs");
    bool invariant = specparam->hasAttr("path_pulse_invariant");
    if (corners && (invariant || corners.size() != 6 ||
                    llvm::any_of(corners.asArrayRef(),
                                 [](int64_t value) { return value < -1; }))) {
      specparam.emitError("invalid PATHPULSE$ corner limits");
      invalid = true;
      return;
    }
    auto input = specparam->getAttrOfType<StringAttr>("path_pulse_input");
    auto output = specparam->getAttrOfType<StringAttr>("path_pulse_output");
    if (bool(input) != bool(output) ||
        (input && (suffix.empty() || input.getValue().empty() ||
                   output.getValue().empty()))) {
      specparam.emitError("invalid PATHPULSE$ terminal metadata");
      invalid = true;
      return;
    }
    StringRef source;
    StringRef destination;
    if (input) {
      source = input.getValue();
      destination = output.getValue();
    } else if (!suffix.empty()) {
      auto split = suffix.split('$');
      if (split.first.empty() || split.second.empty()) {
        emitError(getSemanticLocation(specparam))
            << "PATHPULSE$ path name is malformed";
        invalid = true;
        return;
      }
      source = split.first;
      destination = split.second;
    }
    pathPulseLimits[pulseOwner(specparam)].push_back(
        {source, destination, reject.getInt(), error.getInt(), corners,
         invariant, bool(input)});
  });

  semanticRoot->walk([&](semantic::SVTimingPathSymbolOp path) {
    if (!path->hasAttr("talos.simple_timing_path"))
      return;
    auto inputs = path->getAttrOfType<ArrayAttr>("timing_input_terminals");
    auto output = path->getAttrOfType<DictionaryAttr>("timing_output_terminal");
    auto polarity = path->getAttrOfType<IntegerAttr>("timing_polarity");
    auto edgeIdentifier =
        path->getAttrOfType<IntegerAttr>("timing_edge_identifier");
    auto edgePolarity =
        path->getAttrOfType<IntegerAttr>("timing_edge_polarity");
    bool edgeSensitive = path->hasAttr("timing_edge_sensitive");
    int64_t edgeIdentifierValue = edgeIdentifier ? edgeIdentifier.getInt() : 0;
    int64_t edgePolarityValue = edgePolarity ? edgePolarity.getInt() : 0;
    auto delays = path->getAttrOfType<DenseI64ArrayAttr>("timing_delay_fs");
    if (!inputs || inputs.empty() || !output || !polarity ||
        polarity.getInt() < 0 || polarity.getInt() > 2 ||
        edgeIdentifierValue < 0 || edgeIdentifierValue > 3 ||
        edgePolarityValue < 0 || edgePolarityValue > 2 ||
        (!edgeSensitive &&
         (edgeIdentifierValue != 0 || edgePolarityValue != 0)) ||
        !delays ||
        (delays.size() != 1 && delays.size() != 2 && delays.size() != 3 &&
         delays.size() != 6 && delays.size() != 12)) {
      emitError(getSemanticLocation(path))
          << "simple specify path is missing frozen terminal or delay data";
      invalid = true;
      return;
    }
    auto parseTerminal = [&](Attribute attr) -> std::optional<TimingTerminal> {
      auto terminal = dyn_cast<DictionaryAttr>(attr);
      auto terminalPath =
          terminal ? terminal.getAs<StringAttr>("path") : StringAttr{};
      auto rootWidth =
          terminal ? terminal.getAs<IntegerAttr>("root_width") : IntegerAttr{};
      auto low = terminal ? terminal.getAs<IntegerAttr>("low") : IntegerAttr{};
      auto width =
          terminal ? terminal.getAs<IntegerAttr>("width") : IntegerAttr{};
      auto lsb = terminal ? terminal.getAs<IntegerAttr>("lsb") : IntegerAttr{};
      if (!terminalPath || !rootWidth || rootWidth.getInt() <= 0 || !low ||
          low.getInt() < 0 || !width || width.getInt() <= 0 ||
          (edgeSensitive && (!lsb || lsb.getInt() < 0)) ||
          static_cast<uint64_t>(low.getInt()) >=
              static_cast<uint64_t>(rootWidth.getInt()) ||
          static_cast<uint64_t>(width.getInt()) >
              static_cast<uint64_t>(rootWidth.getInt()) -
                  static_cast<uint64_t>(low.getInt()))
        return std::nullopt;
      uint64_t lsbValue = lsb ? static_cast<uint64_t>(lsb.getInt())
                              : static_cast<uint64_t>(low.getInt());
      if (lsbValue < static_cast<uint64_t>(low.getInt()) ||
          lsbValue >= static_cast<uint64_t>(low.getInt()) +
                          static_cast<uint64_t>(width.getInt()))
        return std::nullopt;
      return TimingTerminal{terminalPath.getValue().str(),
                            static_cast<uint64_t>(rootWidth.getInt()),
                            static_cast<uint64_t>(low.getInt()),
                            static_cast<uint64_t>(width.getInt()), lsbValue};
    };
    SmallVector<TimingTerminal, 2> inputPaths;
    for (Attribute attr : inputs) {
      std::optional<TimingTerminal> input = parseTerminal(attr);
      if (!input) {
        emitError(getSemanticLocation(path))
            << "simple specify path has malformed terminal data";
        invalid = true;
        return;
      }
      inputPaths.push_back(std::move(*input));
    }
    std::optional<TimingTerminal> outputTerminal = parseTerminal(output);
    if (!outputTerminal) {
      emitError(getSemanticLocation(path))
          << "simple specify path has malformed output terminal data";
      invalid = true;
      return;
    }
    auto pathOperands = getSpecifyPathOperands(path);
    bool ifnone = path->hasAttr("timing_ifnone");
    if (!pathOperands) {
      emitError(getSemanticLocation(path))
          << "simple conditional specify path has malformed condition data";
      invalid = true;
      return;
    }
    auto connectionFull =
        path->getAttrOfType<BoolAttr>("timing_connection_full");
    if (!connectionFull) {
      emitError(getSemanticLocation(path))
          << "simple specify path has no frozen connection kind";
      invalid = true;
      return;
    }
    bool full = connectionFull.getValue();
    SmallVector<int64_t, 12> normalizedDelays(delays.asArrayRef());
    auto globalReject = sim::get<sim::metadata::PulseRejectPercent>(module);
    auto globalError = sim::get<sim::metadata::PulseErrorPercent>(module);
    uint64_t pulsePrecision = designPrecisionFs;
    if (auto instance =
            path->getParentOfType<semantic::SVInstanceBodySymbolOp>())
      if (auto scale =
              instance->getAttrOfType<IntegerAttr>("time_precision_fs"))
        pulsePrecision = getUnsigned64(scale).value_or(0);
    uint64_t rejectPercent = globalReject ? globalReject.getUInt() : 100;
    uint64_t errorPercent = globalError ? globalError.getUInt() : 100;
    if (!pulsePrecision || rejectPercent > errorPercent || errorPercent > 100) {
      path.emitError("invalid specify path pulse precision or percentages");
      invalid = true;
      return;
    }
    // IEEE 1800-2023 3.14.1, 30.7.2 and 32.7. A path's time precision
    // applies both to its original default limits and to SDF updates.
    auto percentLimits = [&](ArrayRef<int64_t> delays, uint64_t numerator,
                             unsigned fractionalDigits = 2) {
      const std::string digits = std::to_string(numerator);
      SmallVector<int64_t, 12> result;
      result.reserve(delays.size());
      for (int64_t delay : delays)
        result.push_back(
            scaleSDFPulse(delay, pulsePrecision, {digits, fractionalDigits})
                .value_or(-1));
      return result;
    };
    SmallVector<int64_t, 12> rejectLimits, errorLimits;
    auto leafName = [](StringRef value) { return value.rsplit('.').second; };
    const PathPulseLimit *selectedPulse = nullptr;
    auto ownerPulses = pathPulseLimits.find(pulseOwner(path));
    if (ownerPulses != pathPulseLimits.end())
      for (const PathPulseLimit &pulse : ownerPulses->second) {
        StringRef source = inputPaths.front().path,
                  destination = outputTerminal->path;
        if (!pulse.exactTerminals) {
          source = leafName(source);
          destination = leafName(destination);
        }
        bool matches =
            pulse.source.empty() ||
            (source == pulse.source && destination == pulse.destination);
        if (matches && (!selectedPulse || !pulse.source.empty()))
          selectedPulse = &pulse;
      }
    auto sdfPlan = path->getAttrOfType<ArrayAttr>("sdf_pulse_plan");
    // Legacy semantic IR can already contain selected scalar SDF limits.
    auto sdfReject = path->getAttrOfType<IntegerAttr>("sdf_pulse_reject_fs");
    auto sdfError = path->getAttrOfType<IntegerAttr>("sdf_pulse_error_fs");
    auto sdfRejectPercent =
        path->getAttrOfType<IntegerAttr>("sdf_pulse_reject_millipercent");
    auto sdfErrorPercent =
        path->getAttrOfType<IntegerAttr>("sdf_pulse_error_millipercent");
    std::optional<ReplayedPathTiming> sdfTiming;
    if (sdfPlan) {
      std::optional<AuthoredPulseSeed> sourcePulse;
      if (selectedPulse)
        sourcePulse =
            AuthoredPulseSeed{selectedPulse->reject, selectedPulse->error};
      sdfTiming = replaySDFPulsePlan(sdfPlan, pulsePrecision, sourcePulse,
                                     rejectPercent, errorPercent);
      if (!sdfTiming || sdfTiming->delays !=
                            timing::expandPathDelays(normalizedDelays.data(),
                                                     normalizedDelays.size())) {
        path.emitError("cannot replay SDF module-path delays and pulse limits");
        invalid = true;
        return;
      }
      size_t count = *llvm::find_if(pathArities, [&](size_t arity) {
        return fitsPathArity(*sdfTiming, arity);
      });
      normalizedDelays.assign(sdfTiming->delays.begin(),
                              sdfTiming->delays.begin() + count);
      rejectLimits.assign(sdfTiming->reject.begin(),
                          sdfTiming->reject.begin() + count);
      errorLimits.assign(sdfTiming->error.begin(),
                         sdfTiming->error.begin() + count);
    } else {
      auto selectLimits = [&](IntegerAttr absolute, IntegerAttr percentage,
                              int64_t authored, uint64_t defaultPercent,
                              SmallVectorImpl<int64_t> &limits) {
        if (percentage) {
          uint64_t value = percentage.getUInt();
          if (value > 100000)
            return false;
          limits = percentLimits(normalizedDelays, value, 5);
        } else if (absolute || selectedPulse) {
          limits.assign(normalizedDelays.size(),
                        absolute ? absolute.getInt() : authored);
        } else {
          limits = percentLimits(normalizedDelays, defaultPercent);
        }
        return true;
      };
      if (!selectLimits(sdfReject, sdfRejectPercent,
                        selectedPulse ? selectedPulse->reject : 0,
                        rejectPercent, rejectLimits) ||
          !selectLimits(sdfError, sdfErrorPercent,
                        selectedPulse ? selectedPulse->error : 0, errorPercent,
                        errorLimits)) {
        path.emitError("invalid SDF path pulse percentages");
        invalid = true;
        return;
      }
      for (auto [reject, error] : llvm::zip_equal(rejectLimits, errorLimits))
        if (reject < 0 || error < reject) {
          path.emitError(
              "path reject and error limits must be nonnegative and ordered");
          invalid = true;
          return;
        }
    }
    if (preserveVPIMethodBindings && path->hasAttr("timing_source_terminals")) {
      // Freeze the effective banks on the authored path before splitting the
      // executable rules by pulse style, output bit range, or driver.
      auto ticks = [&](ArrayRef<int64_t> femtoseconds) -> DenseI64ArrayAttr {
        SmallVector<int64_t, 12> values;
        for (int64_t value : femtoseconds) {
          if (value < 0 || uint64_t(value) % designPrecisionFs)
            return {};
          values.push_back(uint64_t(value) / designPrecisionFs);
        }
        return builder.getDenseI64ArrayAttr(values);
      };
      auto corners =
          path->getAttrOfType<DenseI64ArrayAttr>("timing_delay_corners_fs");
      const int64_t compactCornerCount = 3 * delays.size();
      if (corners && corners.size() != compactCornerCount &&
          corners.size() != 36) {
        path.emitError("module-path timing corner arity does not match");
        invalid = true;
        return;
      }
      bool delayInvariant = path->hasAttr("timing_delay_invariant");
      bool legacyPulseOverrides = sdfReject || sdfError || sdfRejectPercent ||
                                  sdfErrorPercent ||
                                  path->hasAttr("sdf_unselected_pulse_limits");
      std::optional<std::array<ReplayedPathTiming, 3>> pathTimingCorners;
      auto delaysAt = [&](unsigned corner) -> ArrayRef<int64_t> {
        if (!corners)
          return normalizedDelays;
        size_t arity = corners.size() / 3;
        return corners.asArrayRef().slice(corner * arity, arity);
      };
      auto plans = path->getAttrOfType<ArrayAttr>("sdf_pulse_corner_plans");
      if (sdfTiming && plans && (corners || delayInvariant)) {
        auto selected =
            plans.size() == 4 ? dyn_cast<IntegerAttr>(plans[0]) : IntegerAttr{};
        if (!selected || !selected.getType().isSignlessInteger(32) ||
            selected.getUInt() >= 3 ||
            !isa<UnitAttr>(plans[1 + selected.getUInt()])) {
          path.emitError("invalid SDF pulse corner plans");
          invalid = true;
          return;
        }
        auto &replayed = pathTimingCorners.emplace();
        for (unsigned index = 0; index != replayed.size(); ++index) {
          Attribute candidate = plans[index + 1];
          auto plan = isa<UnitAttr>(candidate) ? sdfPlan
                                               : dyn_cast<ArrayAttr>(candidate);
          std::optional<AuthoredPulseSeed> seed;
          if (selectedPulse)
            seed = selectedPulse->atCorner(index);
          auto result = index == selected.getUInt()
                            ? sdfTiming
                            : replaySDFPulsePlan(plan, pulsePrecision, seed,
                                                 rejectPercent, errorPercent);
          auto expected = delaysAt(index);
          if (!result ||
              result->delays !=
                  timing::expandPathDelays(expected.data(), expected.size())) {
            pathTimingCorners.reset();
            break;
          }
          replayed[index] = *result;
        }
      } else if (!sdfPlan && selectedPulse && !legacyPulseOverrides &&
                 (corners || delayInvariant)) {
        auto &retained = pathTimingCorners.emplace();
        for (unsigned index = 0; index != retained.size(); ++index) {
          auto pulse = selectedPulse->atCorner(index);
          if (!pulse.reject || !pulse.error || *pulse.reject > *pulse.error) {
            pathTimingCorners.reset();
            break;
          }
          auto values = delaysAt(index);
          retained[index].delays =
              timing::expandPathDelays(values.data(), values.size());
          retained[index].reject.fill(*pulse.reject);
          retained[index].error.fill(*pulse.error);
        }
      }
      // Alternate corners can require explicit transitions even when the
      // active executable rule retains its compact representation.
      size_t count = normalizedDelays.size();
      size_t reflectionArity =
          corners && size_t(corners.size()) != 3 * count ? 12 : count;
      if (sdfTiming || pathTimingCorners) {
        const size_t delayArity = corners ? corners.size() / 3 : count;
        ReplayedPathTiming active{
            timing::expandPathDelays(normalizedDelays.data(), count),
            timing::expandPathDelays(rejectLimits.data(), count),
            timing::expandPathDelays(errorLimits.data(), count)};
        reflectionArity = *llvm::find_if(pathArities, [&](size_t arity) {
          if (!fitsPathArity(active, arity))
            return false;
          if (pathTimingCorners)
            return llvm::all_of(*pathTimingCorners, [&](const auto &corner) {
              return fitsPathArity(corner, arity);
            });
          // Delay-only alternatives can remain available when a pulse
          // corner depends on an unavailable authored limit.
          if (corners)
            for (unsigned index = 0; index != 3; ++index)
              if (!fitsPathArity(
                      timing::expandPathDelays(corners.asArrayRef().data() +
                                                   index * delayArity,
                                               delayArity),
                      arity))
                return false;
          return true;
        });
      }
      auto reflected = [&](ArrayRef<int64_t> bank) -> DenseI64ArrayAttr {
        if (bank.size() == reflectionArity)
          return ticks(bank);
        auto expanded = timing::expandPathDelays(bank.data(), bank.size());
        return ticks(ArrayRef(expanded).take_front(reflectionArity));
      };
      auto active = reflected(normalizedDelays);
      auto reject = reflected(rejectLimits);
      auto error = reflected(errorLimits);
      if (!active || !reject || !error) {
        path.emitError("module-path timing is not in design precision ticks");
        invalid = true;
        return;
      }
      bool defaultPulse = !selectedPulse && !sdfPlan && !legacyPulseOverrides;
      bool pulseInvariant = delayInvariant && defaultPulse;
      DenseI64ArrayAttr delayCorners, rejectCorners, errorCorners;
      if (corners) {
        SmallVector<int64_t, 36> values;
        size_t arity = corners.size() / 3;
        for (unsigned index = 0; index != 3; ++index) {
          auto valuesAtCorner =
              corners.asArrayRef().slice(index * arity, arity);
          if (arity == reflectionArity) {
            llvm::append_range(values, valuesAtCorner);
          } else {
            auto expanded =
                timing::expandPathDelays(valuesAtCorner.data(), arity);
            llvm::append_range(values,
                               ArrayRef(expanded).take_front(reflectionArity));
          }
        }
        delayCorners = ticks(values);
        if (!delayCorners) {
          path.emitError(
              "module-path timing corner is not in design precision ticks");
          invalid = true;
          return;
        }
        if (defaultPulse) {
          rejectCorners = ticks(percentLimits(values, rejectPercent));
          errorCorners = ticks(percentLimits(values, errorPercent));
        }
      }
      if (pathTimingCorners) {
        PathBank activeReject =
            timing::expandPathDelays(rejectLimits.data(), count);
        PathBank activeError =
            timing::expandPathDelays(errorLimits.data(), count);
        pulseInvariant =
            (delayInvariant || (reject != active && error != active)) &&
            llvm::all_of(*pathTimingCorners, [&](const auto &corner) {
              return corner.reject == activeReject &&
                     corner.error == activeError;
            });
        if (!pulseInvariant) {
          SmallVector<int64_t, 36> rejects, errors;
          for (const auto &corner : *pathTimingCorners) {
            llvm::append_range(
                rejects, ArrayRef(corner.reject).take_front(reflectionArity));
            llvm::append_range(
                errors, ArrayRef(corner.error).take_front(reflectionArity));
          }
          rejectCorners = ticks(rejects);
          errorCorners = ticks(errors);
          if (!rejectCorners || !errorCorners) {
            path.emitError("pulse corner is not in design precision ticks");
            invalid = true;
            return;
          }
        }
      }
      auto timing = sim::VPIPathTimingAttr::getChecked(
          [&] { return path.emitError(); }, builder.getContext(), active,
          reject == active ? DenseI64ArrayAttr{} : reject,
          error == active ? DenseI64ArrayAttr{} : error, delayInvariant,
          pulseInvariant, delayCorners, rejectCorners, errorCorners);
      if (!timing) {
        invalid = true;
        return;
      }
      path->setAttr("vpi_path_timing", timing);
    }
    SmallVector<uint64_t, 6> pulseBoundaries{
        outputTerminal->low, outputTerminal->low + outputTerminal->width};
    ArrayRef<PulseStyleRange> outputStyles;
    if (auto styles = pulseStyles.find(path->getParentOp());
        styles != pulseStyles.end()) {
      auto found = styles->second.find(outputTerminal->path);
      if (found != styles->second.end()) {
        outputStyles = found->second;
        for (const PulseStyleRange &style : outputStyles) {
          uint64_t pathEnd = outputTerminal->low + outputTerminal->width;
          uint64_t styleEnd = style.low + style.width;
          if (style.low >= pathEnd || outputTerminal->low >= styleEnd)
            continue;
          pulseBoundaries.push_back(std::max(style.low, outputTerminal->low));
          pulseBoundaries.push_back(std::min(styleEnd, pathEnd));
        }
      }
    }
    llvm::sort(pulseBoundaries);
    pulseBoundaries.erase(
        std::unique(pulseBoundaries.begin(), pulseBoundaries.end()),
        pulseBoundaries.end());
    for (auto [segmentLow, segmentEnd] :
         llvm::zip(ArrayRef<uint64_t>(pulseBoundaries).drop_back(),
                   ArrayRef<uint64_t>(pulseBoundaries).drop_front())) {
      if (segmentLow == segmentEnd)
        continue;
      bool pulseOnDetect = false;
      bool pulseShowCancelled = false;
      for (const PulseStyleRange &style : outputStyles) {
        if (style.low > segmentLow || style.low + style.width < segmentEnd)
          continue;
        if (style.kind == 0)
          pulseOnDetect = false;
        else if (style.kind == 1)
          pulseOnDetect = true;
        else if (style.kind == 2)
          pulseShowCancelled = true;
        else
          pulseShowCancelled = false;
      }
      // IEEE 1800-2017 30.7.4.1-.2 gives invocation controls precedence over
      // specify-block declarations. Preserve that precedence after range
      // splitting so it cannot vary accidentally across packed output bits.
      if (auto global = sim::get<sim::metadata::PulseOnDetect>(module))
        pulseOnDetect = global.getValue();
      if (auto global = sim::get<sim::metadata::PulseShowCancelled>(module))
        pulseShowCancelled = global.getValue();
      TimingTerminal segment = *outputTerminal;
      segment.low = segmentLow;
      segment.width = segmentEnd - segmentLow;
      SmallVector<TimingTerminal, 2> segmentInputs = inputPaths;
      // IEEE 1800-2017 30.7.4 attaches style to each declared path output.
      // Split only at static style boundaries so packed execution remains a
      // few ordinary rules.  For a parallel path, Clause 30.3 maps source and
      // destination bits positionally; a full or edge-sensitive path retains
      // its complete source terminal for every destination segment.
      if (!full && !edgeSensitive) {
        uint64_t delta = segmentLow - outputTerminal->low;
        for (TimingTerminal &input : segmentInputs) {
          input.low += delta;
          input.width = segment.width;
          input.lsb = input.low;
        }
      }
      simpleTimingPaths[outputTerminal->path].push_back(
          {path, segmentInputs, segment, full,
           static_cast<int32_t>(polarity.getInt()), edgeSensitive,
           static_cast<int32_t>(edgeIdentifierValue),
           static_cast<int32_t>(edgePolarityValue), normalizedDelays,
           rejectLimits, errorLimits, pulseOnDetect, pulseShowCancelled,
           pathOperands->condition, ifnone});
    }
  });

  // Negative combined timing checks need one delayed copy per original
  // terminal across the complete design instance.  Solve that inventory here,
  // before isolated timing actors are formed; no runtime timing-check table or
  // name lookup is needed after these descriptor IDs are frozen.
  struct NegativeTimingCheckPlan {
    semantic::SVSystemTimingCheckSymbolOp check;
    int32_t kind = 0;
    unsigned reference = 0;
    unsigned data = 0;
    int64_t limit0 = 0;
    int64_t limit1 = 0;
  };
  SmallVector<NegativeTimingCheckPlan> negativeChecks;
  using NegativeTerminalKey = std::pair<unsigned, uint64_t>;
  llvm::DenseMap<NegativeTerminalKey, unsigned> negativeTerminalIndices;
  constexpr size_t maxNegativeTimingChecks = 65536;
  constexpr size_t maxNegativeTimingTerminals = 65536;
  constexpr uint64_t maxNegativeTimingRelaxations = 16 * 1024 * 1024;

  auto timingEvent = [](semantic::SVSystemTimingCheckSymbolOp check,
                        unsigned argument) -> Operation * {
    auto children = check->getAttrOfType<DenseI64ArrayAttr>(
        "timing_check_arg_expression_children");
    SmallVector<Operation *> roots = getChildren(check);
    if (!children || argument >= children.size())
      return nullptr;
    int64_t child = children[argument];
    if (child < 0 || static_cast<size_t>(child) >= roots.size())
      return nullptr;
    return roots[child];
  };
  auto timingEventPath = [&](semantic::SVSystemTimingCheckSymbolOp check,
                             unsigned argument) -> std::optional<StringRef> {
    Operation *expression = timingEvent(check, argument);
    if (!expression)
      return std::nullopt;
    while (isa<semantic::SVConversionExpressionOp>(expression)) {
      SmallVector<Operation *> nested = getChildren(expression);
      if (nested.size() != 1)
        return std::nullopt;
      expression = nested.front();
    }
    if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
      return named.getReferencedPath();
    if (auto hierarchical =
            dyn_cast<semantic::SVHierarchicalValueExpressionOp>(expression))
      return hierarchical.getReferencedPath();
    return std::nullopt;
  };
  auto terminalKey = [&](StringRef path) -> std::optional<NegativeTerminalKey> {
    auto descriptor = descriptors.find(path);
    if (descriptor == descriptors.end())
      return std::nullopt;
    return NegativeTerminalKey{static_cast<unsigned>(descriptor->second.kind),
                               descriptor->second.id};
  };
  auto isWholeTimingTerminal = [&](StringRef path) {
    auto descriptor = descriptors.find(path);
    return descriptor != descriptors.end() &&
           (descriptor->second.kind == DescriptorInfo::Kind::Storage ||
            descriptor->second.kind == DescriptorInfo::Kind::Net) &&
           descriptor->second.viewIndices.empty() &&
           descriptor->second.viewOffset == 0 &&
           descriptor->second.packedViewOffset == 0 &&
           (!descriptor->second.rootType ||
            descriptor->second.rootType == descriptor->second.type);
  };
  // Slang's semantic timing-check kind order is shared with actor lowering.
  auto timingKind = [](semantic::SVSystemTimingCheckSymbolOp check) {
    auto kind = check->getAttrOfType<IntegerAttr>("timing_check_kind");
    return kind && kind.getType().isSignlessInteger(32)
               ? static_cast<int32_t>(kind.getInt())
               : 0;
  };
  auto isSkewCheck = [&](semantic::SVSystemTimingCheckSymbolOp check) {
    int32_t kind = timingKind(check);
    return kind >= 7 && kind <= 9;
  };
  auto terminalIndex = [&](StringRef path,
                           Location location) -> std::optional<unsigned> {
    auto descriptor = descriptors.find(path);
    if (!isWholeTimingTerminal(path)) {
      emitError(location)
          << "negative timing-check event must name one whole direct packed "
             "storage or net terminal";
      invalid = true;
      return std::nullopt;
    }
    NegativeTerminalKey key{static_cast<unsigned>(descriptor->second.kind),
                            descriptor->second.id};
    auto existing = negativeTerminalIndices.find(key);
    if (existing != negativeTerminalIndices.end())
      return existing->second;
    if (negativeTimingTerminals.size() == maxNegativeTimingTerminals) {
      emitError(location)
          << "negative timing-check delayed-terminal inventory exceeds "
             "the static planning limit";
      invalid = true;
      return std::nullopt;
    }
    std::optional<unsigned> width =
        sim::getPackedWidth(descriptor->second.type);
    if (!width || *width == 0) {
      emitError(location)
          << "negative timing-check event terminal is not packed";
      invalid = true;
      return std::nullopt;
    }
    unsigned index = negativeTimingTerminals.size();
    negativeTerminalIndices[key] = index;
    NegativeTimingDelayedTerminalPlan plan;
    plan.sourcePath = path.str();
    plan.source = descriptor->second;
    negativeTimingTerminals.push_back(std::move(plan));
    return index;
  };
  auto affectedTerminal = [&](StringRef path) {
    auto key = terminalKey(path);
    return key && negativeTerminalIndices.contains(*key);
  };

  semanticRoot->walk([&](semantic::SVSystemTimingCheckSymbolOp check) {
    if (!check->hasAttr("talos.negative_timing_check") ||
        check->hasAttr("talos.invalid_negative_timing_window"))
      return;
    if (!sim::has<sim::metadata::BasicTimingCheck>(check))
      return; // PrepareValidation owns the optional-argument diagnostic.
    if (negativeChecks.size() == maxNegativeTimingChecks) {
      emitError(getSemanticLocation(check))
          << "negative timing-check inventory exceeds the static planning "
             "limit";
      invalid = true;
      return;
    }
    int32_t kind = timingKind(check);
    auto times =
        check->getAttrOfType<DenseI64ArrayAttr>("timing_check_arg_time_fs");
    std::optional<StringRef> referencePath = timingEventPath(check, 0);
    std::optional<StringRef> dataPath = timingEventPath(check, 1);
    if ((kind != 3 && kind != 6) || !times || times.size() <= 3 ||
        !referencePath || !dataPath ||
        designPrecisionFs > static_cast<uint64_t>(INT64_MAX) ||
        times[2] % static_cast<int64_t>(designPrecisionFs) != 0 ||
        times[3] % static_cast<int64_t>(designPrecisionFs) != 0) {
      emitError(getSemanticLocation(check))
          << "negative timing check has no exact static direct design-"
             "precision ABI";
      invalid = true;
      return;
    }
    std::optional<unsigned> reference =
        terminalIndex(*referencePath, getSemanticLocation(check));
    std::optional<unsigned> data =
        terminalIndex(*dataPath, getSemanticLocation(check));
    if (!reference || !data)
      return;
    negativeChecks.push_back(
        {check, kind, *reference, *data,
         times[2] / static_cast<int64_t>(designPrecisionFs),
         times[3] / static_cast<int64_t>(designPrecisionFs)});
  });

  if (!negativeChecks.empty() && !invalid) {
    llvm::DenseSet<Operation *> negativeDeclarations;
    for (const NegativeTimingCheckPlan &check : negativeChecks)
      negativeDeclarations.insert(check.check);
    // IEEE 1800-2017 31.9.1 requires every non-skew timing check sharing a
    // delayed terminal to be rebound and adjusted.  This first tranche rejects
    // such a component rather than running the existing actor on an undelayed
    // approximation.
    semanticRoot->walk([&](semantic::SVSystemTimingCheckSymbolOp check) {
      if (negativeDeclarations.contains(check) || isSkewCheck(check))
        return;
      for (unsigned argument : {0u, 1u}) {
        std::optional<StringRef> path = timingEventPath(check, argument);
        if (path && affectedTerminal(*path)) {
          emitError(getSemanticLocation(check))
              << "IEEE 1800-2017 31.9.1 delayed terminal '" << *path
              << "' also participates in another timing-check kind; that "
                 "cross-kind component is not executable yet";
          invalid = true;
          return;
        }
      }
    });
    for (auto &entry : simpleTimingPaths)
      for (const SimpleTimingPath &path : entry.second)
        for (const TimingTerminal &input : path.inputs)
          if (affectedTerminal(input.path)) {
            emitError(getSemanticLocation(path.declaration))
                << "IEEE 1800-2017 31.9.1 delayed terminal '" << input.path
                << "' also sources a Clause 30 propagation path; path-delay "
                   "flooring for that component is not executable yet";
            invalid = true;
          }
  }

  // Run the same 31.9.1 repair for execution and for cold VPI corner data.
  auto solveNegativeWindows =
      [&](MutableArrayRef<NegativeTimingCheckPlan> checks,
          MutableArrayRef<int64_t> delays, uint64_t &relaxationWork,
          bool report) -> LogicalResult {
    auto diagnose = [&](Location location, const Twine &message) {
      if (report)
        emitError(location) << message;
    };
    struct ConstraintEdge {
      unsigned from;
      unsigned to;
      int64_t weight;
    };
    SmallVector<SmallVector<unsigned>> incidentChecks(delays.size());
    for (auto [checkIndex, check] : llvm::enumerate(checks)) {
      incidentChecks[check.reference].push_back(checkIndex);
      if (check.data != check.reference)
        incidentChecks[check.data].push_back(checkIndex);
    }
    while (true) {
      SmallVector<ConstraintEdge> constraints;
      constraints.reserve(checks.size() * 2);
      bool arithmeticInvalid = false;
      auto checkedI64 = [&](const __int128 value, Location location,
                            StringRef purpose) -> std::optional<int64_t> {
        if (value < INT64_MIN || value > INT64_MAX) {
          diagnose(location, Twine("negative timing-check ") + purpose +
                                 " exceeds the signed tick range");
          arithmeticInvalid = true;
          return std::nullopt;
        }
        return static_cast<int64_t>(value);
      };
      for (const NegativeTimingCheckPlan &check : checks) {
        if (check.limit0 >= 0 && check.limit1 >= 0)
          continue;
        // IEEE 1800-2017 31.9.1 makes both original window endpoints open.
        // On the integer precision lattice the delayed copies therefore need
        // a strict one-tick interior:
        // setuphold: -setup+1 <= dR-dD <= hold-1;
        // recrem:     1-removal <= dR-dD <= recovery-1.
        // This is the 0.01 margin that produces the exact 31.9.2 example
        // delays 10.01, 20.02, and 2.02.
        __int128 lower = check.kind == 3
                             ? -static_cast<__int128>(check.limit0) + 1
                             : 1 - static_cast<__int128>(check.limit1);
        __int128 upper = check.kind == 3
                             ? static_cast<__int128>(check.limit1) - 1
                             : static_cast<__int128>(check.limit0) - 1;
        std::optional<int64_t> lowerTick = checkedI64(
            lower, getSemanticLocation(check.check), "lower delay bound");
        std::optional<int64_t> reverseTick = checkedI64(
            -upper, getSemanticLocation(check.check), "upper delay bound");
        if (!lowerTick || !reverseTick)
          continue;
        constraints.push_back({check.data, check.reference, *lowerTick});
        constraints.push_back({check.reference, check.data, *reverseTick});
      }
      if (arithmeticInvalid)
        return failure();
      llvm::fill(delays, int64_t{0});
      std::optional<unsigned> infeasibleTerminal;
      for (size_t iteration = 0; iteration < delays.size(); ++iteration) {
        bool changed = false;
        for (const ConstraintEdge &edge : constraints) {
          if (++relaxationWork > maxNegativeTimingRelaxations) {
            diagnose(getSemanticLocation(checks.front().check),
                     "negative timing-check constraint solving exceeds the "
                     "static planning work limit");
            return failure();
          }
          __int128 candidate =
              static_cast<__int128>(delays[edge.from]) + edge.weight;
          if (candidate > INT64_MAX) {
            diagnose(getSemanticLocation(checks.front().check),
                     "negative timing-check delayed signal exceeds the "
                     "supported simulation-time range");
            return failure();
          }
          if (candidate > delays[edge.to]) {
            delays[edge.to] = static_cast<int64_t>(candidate);
            changed = true;
            if (iteration + 1 == delays.size() && !infeasibleTerminal)
              infeasibleTerminal = edge.to;
          }
        }
        if (!changed)
          break;
      }
      if (!infeasibleTerminal)
        return success();

      llvm::SmallDenseSet<unsigned> inconsistentTerminals;
      inconsistentTerminals.insert(*infeasibleTerminal);
      SmallVector<unsigned> pending{*infeasibleTerminal};
      while (!pending.empty()) {
        unsigned terminal = pending.pop_back_val();
        for (unsigned checkIndex : incidentChecks[terminal]) {
          // Component discovery is part of the same statically bounded solve,
          // not an uncharged all-edge rescan for every newly reached terminal.
          if (++relaxationWork > maxNegativeTimingRelaxations) {
            diagnose(getSemanticLocation(checks.front().check),
                     "negative timing-check constraint solving exceeds the "
                     "static planning work limit");
            return failure();
          }
          const NegativeTimingCheckPlan &check = checks[checkIndex];
          if (check.limit0 >= 0 && check.limit1 >= 0)
            continue;
          if (inconsistentTerminals.insert(check.reference).second)
            pending.push_back(check.reference);
          if (inconsistentTerminals.insert(check.data).second)
            pending.push_back(check.data);
        }
      }
      NegativeTimingCheckPlan *repair = nullptr;
      bool repairFirst = false;
      int64_t smallest = 0;
      for (NegativeTimingCheckPlan &check : checks) {
        if (!inconsistentTerminals.contains(check.reference) &&
            !inconsistentTerminals.contains(check.data))
          continue;
        for (bool first : {true, false}) {
          int64_t value = first ? check.limit0 : check.limit1;
          if (value < 0 && (!repair || value < smallest)) {
            repair = &check;
            repairFirst = first;
            smallest = value;
          }
        }
      }
      if (!repair) {
        diagnose(getSemanticLocation(checks.front().check),
                 "negative timing-check constraints are inconsistent after "
                 "all negative limits were repaired");
        return failure();
      }
      if (report)
        emitWarning(getSemanticLocation(repair->check))
            << "IEEE 1800-2017 31.9.1 mutually inconsistent delayed-signal "
               "constraints; changing smallest negative limit "
            << smallest << " ticks to 0 and recalculating";
      (repairFirst ? repair->limit0 : repair->limit1) = 0;
    }
  };

  auto adjustedNegativeLimits = [](const NegativeTimingCheckPlan &check,
                                   ArrayRef<int64_t> delays) {
    __int128 shift =
        static_cast<__int128>(delays[check.reference]) - delays[check.data];
    if (check.kind != 3)
      shift = -shift;
    return std::array<__int128, 2>{check.limit0 + shift, check.limit1 - shift};
  };
  if (!negativeChecks.empty() && !invalid) {
    SmallVector<int64_t> delays(negativeTimingTerminals.size());
    uint64_t work = 0;
    invalid = failed(solveNegativeWindows(negativeChecks, delays, work, true));
    if (!invalid) {
      for (auto [index, delay] : llvm::enumerate(delays))
        negativeTimingTerminals[index].delayTicks = delay;
      for (NegativeTimingCheckPlan &check : negativeChecks) {
        auto [adjusted0, adjusted1] = adjustedNegativeLimits(check, delays);
        if (adjusted0 > INT64_MAX || adjusted1 > INT64_MAX) {
          emitError(getSemanticLocation(check.check))
              << "negative timing-check adjusted limit exceeds the signed "
                 "tick range";
          invalid = true;
          continue;
        }
        if (adjusted0 <= 0 || adjusted1 <= 0) {
          emitWarning(getSemanticLocation(check.check))
              << "IEEE 1800-2017 31.9.1 adjusted timing-check limit is "
                 "nonpositive; clamping it to 0";
          adjusted0 = std::max<__int128>(adjusted0, 0);
          adjusted1 = std::max<__int128>(adjusted1, 0);
        }
        if (check.check->hasAttr("vpi_timing_check_conditions")) {
          auto original = check.check->getAttrOfType<DenseI64ArrayAttr>(
              "timing_check_arg_time_fs");
          SmallVector<int64_t> effective(original.asArrayRef());
          effective[2] = check.limit0 * static_cast<int64_t>(designPrecisionFs);
          effective[3] = check.limit1 * static_cast<int64_t>(designPrecisionFs);
          check.check->setAttr("timing_check_arg_time_fs",
                               builder.getDenseI64ArrayAttr(effective));
          if (auto corners = check.check->getAttrOfType<DenseI64ArrayAttr>(
                  "vpi_timing_check_limit_corners_fs");
              corners && corners.size() == 7 && corners[0] >= 0 &&
              corners[0] < 3) {
            SmallVector<int64_t, 7> banks(corners.asArrayRef());
            auto active = MutableArrayRef(banks).slice(1 + banks[0] * 2, 2);
            llvm::copy(ArrayRef(effective).slice(2, 2), active.begin());
            check.check->setAttr("vpi_timing_check_limit_corners_fs",
                                 builder.getDenseI64ArrayAttr(banks));
          }
        }
        sim::set<sim::metadata::TimingAdjustedTicks>(
            check.check,
            builder.getDenseI64ArrayAttr({static_cast<int64_t>(adjusted0),
                                          static_cast<int64_t>(adjusted1)}));
        sim::mark<sim::metadata::NegativeTimingAdjusted>(check.check);
        sim::set<sim::metadata::TimingDelayedTerminalIndices>(
            check.check,
            builder.getDenseI64ArrayAttr({static_cast<int64_t>(check.reference),
                                          static_cast<int64_t>(check.data)}));
      }
    }
  }

  if (!invalid && rareFeatures.timingChecks && negativeChecksEnabled &&
      preserveVPIMethodBindings) {
    using Check = semantic::SVSystemTimingCheckSymbolOp;
    auto visitEventPaths = [&](Check check,
                               llvm::function_ref<void(StringRef)> visit) {
      int32_t kind = timingKind(check);
      unsigned count = (kind == 10 || kind == 11) ? 1 : 2;
      for (unsigned slot = 0; slot != count; ++slot)
        if (Operation *event = timingEvent(check, slot))
          event->walk([&](Operation *expression) {
            if (auto named =
                    dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
              visit(named.getReferencedPath());
            else if (auto hierarchical =
                         dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                             expression))
              visit(hierarchical.getReferencedPath());
          });
    };
    auto blockEventPaths = [&](Check check,
                               llvm::DenseSet<NegativeTerminalKey> &terminals) {
      visitEventPaths(check, [&](StringRef path) {
        if (auto key = terminalKey(path))
          terminals.insert(*key);
      });
    };
    llvm::DenseSet<NegativeTerminalKey> unknownTerminals;
    SmallVector<Check> inventory;
    bool hasSignedCorners = false;
    semanticRoot->walk([&](Check check) {
      if (isSkewCheck(check))
        return; // Clause 31.9.1 uses the original signals for skew checks.
      inventory.push_back(check);
      int32_t kind = timingKind(check);
      auto banks = check->getAttrOfType<DenseI64ArrayAttr>(
          "vpi_timing_check_limit_corners_fs");
      if (kind != 3 && kind != 6)
        return;
      if (banks && banks.size() == 7) {
        hasSignedCorners |=
            llvm::any_of(banks.asArrayRef().drop_front(),
                         [](int64_t limit) { return limit < 0; });
      } else {
        // An unproven combined window may require delayed signals in an
        // inactive corner, even when its selected limits are positive.
        blockEventPaths(check, unknownTerminals);
      }
    });
    if (hasSignedCorners || !unknownTerminals.empty()) {
      llvm::DenseSet<Operation *> unavailable;
      llvm::DenseMap<Operation *, unsigned> solved;
      const auto quantum = static_cast<int64_t>(designPrecisionFs);
      for (unsigned corner = 0; corner != 3; ++corner) {
        auto uncertain = unknownTerminals;
        llvm::DenseMap<NegativeTerminalKey, unsigned> vertices;
        llvm::EquivalenceClasses<unsigned> components;
        SmallVector<NegativeTimingCheckPlan> pending;
        llvm::DenseSet<Operation *> candidates;
        auto vertex = [&](NegativeTerminalKey key) {
          return vertices.try_emplace(key, vertices.size()).first->second;
        };
        for (Check check : inventory) {
          int32_t kind = timingKind(check);
          auto banks = check->getAttrOfType<DenseI64ArrayAttr>(
              "vpi_timing_check_limit_corners_fs");
          if ((kind != 3 && kind != 6) || !banks || banks.size() != 7 ||
              banks[0] == corner)
            continue;
          auto limits = banks.asArrayRef().slice(1 + 2 * corner, 2);
          if (limits[0] >= 0 && limits[1] >= 0)
            continue;
          auto precision = getUnsigned64(
              check->getAttrOfType<IntegerAttr>("time_precision_fs"));
          auto reference = timingEventPath(check, 0);
          auto data = timingEventPath(check, 1);
          if (!sim::has<sim::metadata::BasicTimingCheck>(check) || !precision ||
              *precision == 0 ||
              static_cast<__int128>(limits[0]) + limits[1] <= *precision ||
              limits[0] % quantum || limits[1] % quantum || !reference ||
              !data || !isWholeTimingTerminal(*reference) ||
              !isWholeTimingTerminal(*data)) {
            unavailable.insert(check);
            blockEventPaths(check, uncertain);
            continue;
          }
          if (pending.size() == maxNegativeTimingChecks ||
              vertices.size() > maxNegativeTimingTerminals - 2) {
            for (const auto &entry : pending)
              unavailable.insert(entry.check);
            unavailable.insert(check);
            pending.clear();
            break;
          }
          const unsigned refIndex = vertex(*terminalKey(*reference));
          const unsigned dataIndex = vertex(*terminalKey(*data));
          components.unionSets(refIndex, dataIndex);
          pending.push_back({check, kind, refIndex, dataIndex,
                             limits[0] / quantum, limits[1] / quantum});
          candidates.insert(check);
        }
        if (pending.empty() && uncertain.empty())
          continue;

        // Older/exotic declarations can lack an exact alternate window,
        // and other non-skew checks and paths would need rebinding. Leave
        // only the affected components unavailable, including their neighbors.
        llvm::DenseSet<unsigned> blocked;
        auto block = [&](StringRef path) {
          auto key = terminalKey(path);
          if (!key)
            return false;
          auto found = vertices.find(*key);
          if (found != vertices.end()) {
            blocked.insert(components.getLeaderValue(found->second));
            return true;
          }
          return uncertain.contains(*key);
        };
        for (Check check : inventory)
          if (!candidates.contains(check))
            visitEventPaths(check, [&](StringRef path) {
              if (block(path))
                unavailable.insert(check);
            });
        for (const auto &entry : simpleTimingPaths)
          for (const auto &path : entry.second)
            for (const auto &input : path.inputs)
              block(input.path);

        llvm::DenseMap<unsigned, SmallVector<NegativeTimingCheckPlan>> groups;
        for (const auto &check : pending) {
          unsigned leader = components.getLeaderValue(check.reference);
          if (blocked.contains(leader))
            unavailable.insert(check.check);
          else
            groups[leader].push_back(check);
        }
        uint64_t work = 0;
        for (auto &entry : groups) {
          auto &group = entry.second;
          llvm::DenseMap<unsigned, unsigned> local;
          for (auto &check : group) {
            check.reference =
                local.try_emplace(check.reference, local.size()).first->second;
            check.data =
                local.try_emplace(check.data, local.size()).first->second;
          }
          SmallVector<int64_t> delays(local.size());
          bool exact =
              succeeded(solveNegativeWindows(group, delays, work, false));
          if (exact)
            exact = llvm::all_of(group, [&](const auto &check) {
              auto [first, second] = adjustedNegativeLimits(check, delays);
              return first <= INT64_MAX && second <= INT64_MAX;
            });
          for (const auto &check : group) {
            if (!exact) {
              unavailable.insert(check.check);
              continue;
            }
            solved[check.check] |= 1u << corner;
            auto banks = check.check->getAttrOfType<DenseI64ArrayAttr>(
                "vpi_timing_check_limit_corners_fs");
            int64_t first = check.limit0 * quantum;
            int64_t second = check.limit1 * quantum;
            if (banks[1 + 2 * corner] != first ||
                banks[2 + 2 * corner] != second) {
              SmallVector<int64_t, 7> repaired(banks.asArrayRef());
              repaired[1 + 2 * corner] = first;
              repaired[2 + 2 * corner] = second;
              check.check->setAttr("vpi_timing_check_limit_corners_fs",
                                   builder.getDenseI64ArrayAttr(repaired));
            }
          }
        }
      }
      for (Check check : inventory) {
        if (unavailable.contains(check)) {
          check->removeAttr("vpi_timing_check_limit_corners_fs");
          continue;
        }
        auto attr = check->getAttrOfType<DenseI64ArrayAttr>(
            "vpi_timing_check_limit_corners_fs");
        int32_t kind = timingKind(check);
        if (!attr || attr.size() != 7 || (kind != 3 && kind != 6))
          continue;
        unsigned proof = solved.lookup(check);
        if (sim::has<sim::metadata::NegativeTimingAdjusted>(check))
          if (attr[0] >= 0 && attr[0] < 3)
            proof |= 1u << attr[0];
        bool exact = true;
        for (unsigned corner = 0; corner != 3; ++corner)
          if ((attr[1 + 2 * corner] < 0 || attr[2 + 2 * corner] < 0) &&
              !(proof & (1u << corner)))
            exact = false;
        if (exact && proof)
          solvedNegativeCorners.insert(check);
      }
    }
  }

  // IEEE 1800-2023 16.13.5: the records behind each use of the sequence method
  // matched. Four words of time plus one, zero meaning none: the latest two end
  // points of the source, and the latest two ticks of the destination clock.
  if (matchedTrackers != 0) {
    uint64_t firstMatchedStorage = nextStorageId;
    Type wordType = builder.getI64Type();
    for (unsigned word = 0; word != 4 * matchedTrackers; ++word) {
      uint64_t id = nextStorageId++;
      sim::SimStorageDeclOp::create(
          builder, module.getLoc(), id, 0, wordType, sim::Lifetime::Design,
          builder.getStringAttr((Twine("__talos_matched_record_") + Twine(id)).str()),
          builder.getStringAttr("sequence method matched record"),
          schedule::ComputeObservabilityKindAttr{}, sim::VPITypeSemanticsAttr{});
    }
    semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
      if (auto index = call->getAttrOfType<IntegerAttr>("talos.matched_index"))
        call->setAttr("talos.matched_storage",
                      builder.getI64IntegerAttr(firstMatchedStorage +
                                                4 * index.getInt()));
    });
  }

  if (!negativeChecks.empty() && !invalid) {
    for (auto &terminal : negativeTimingTerminals) {
      // IEEE 1800-2017 31.9.1 introduces a delayed terminal only when the
      // solved delay is positive. A zero solution is the original terminal;
      // mirroring it through another Active publication would create a false
      // scheduler dependency and an extra delta-cycle occurrence.
      if (terminal.delayTicks == 0)
        continue;
      if (nextStorageId == UINT64_MAX) {
        emitError(module.getLoc())
            << "negative timing-check delayed signals exceed the storage "
               "descriptor space";
        invalid = true;
        break;
      }
      terminal.delayedStorage = nextStorageId++;
      std::string path = (Twine("__talos_negative_timing_delay_") +
                          Twine(terminal.delayedStorage))
                             .str();
      DescriptorInfo delayed{DescriptorInfo::Kind::Storage,
                             terminal.delayedStorage, terminal.source.scopeId,
                             terminal.source.type,
                             sim::NetResolutionKind::Wire};
      delayed.rootType = terminal.source.type;
      descriptors[path] = delayed;
      sim::SimStorageDeclOp::create(
          builder, module.getLoc(), terminal.delayedStorage,
          terminal.source.scopeId, terminal.source.type, sim::Lifetime::Design,
          builder.getStringAttr(path),
          builder.getStringAttr(
              "implicit negative timing-check delayed signal"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    }
    // IEEE 1800-2023 31.9.1: an explicit delayed signal carries the one delayed
    // copy of its source, which a zero solved delay leaves as the source itself.
    for (const auto &terminal : negativeTimingTerminals) {
      if (!explicitDelayedSources.contains(terminal.sourcePath))
        continue;
      auto copy = terminal.delayTicks == 0
                      ? descriptors.end()
                      : descriptors.find((Twine("__talos_negative_timing_delay_") +
                                          Twine(terminal.delayedStorage))
                                             .str());
      descriptors[getExplicitDelayedSignalPath(terminal.sourcePath)] =
          copy == descriptors.end() ? terminal.source : copy->second;
    }
    for (NegativeTimingCheckPlan &check : negativeChecks) {
      auto indices =
          sim::get<sim::metadata::TimingDelayedTerminalIndices>(check.check);
      if (!indices || indices.size() != 2)
        continue;
      sim::set<sim::metadata::TimingDelayedStorageIds>(
          check.check,
          builder.getDenseI64ArrayAttr(
              {static_cast<int64_t>(
                   negativeTimingTerminals[indices[0]].delayedStorage),
               static_cast<int64_t>(
                   negativeTimingTerminals[indices[1]].delayedStorage)}));
      sim::set<sim::metadata::TimingDelayedSourceDelays>(
          check.check, builder.getDenseI64ArrayAttr(
                           {negativeTimingTerminals[indices[0]].delayTicks,
                            negativeTimingTerminals[indices[1]].delayTicks}));
      sim::remove<sim::metadata::TimingDelayedTerminalIndices>(check.check);
    }
  }
  if (invalid)
    return abort();

  // Map only statically whole, unique driver actors. This is used below to
  // prove the source closure of equal-delay paths through internal zero-delay
  // combinational nets; ambiguous or partial topology remains unsupported.
  llvm::StringMap<Operation *> wholeDriverActors;
  llvm::StringSet<> ambiguousWholeDrivers;
  if (!simpleTimingPaths.empty())
    for (const auto &entry : continuousDrivers) {
      ArrayRef<DriverInfo> drivers = entry.second;
      // A module-path delay is measured from the declared source transition,
      // so folding it onto a destination actor is valid across only
      // zero-delay combinational intermediates. Otherwise the intermediate
      // delay would be added before the path delay instead of being replaced
      // by the module-path timing relationship.
      if (drivers.empty() || entry.first->hasAttr("delay_fs") ||
          getRuntimePropagationDelay(entry.first))
        continue;
      StringRef output = drivers.front().path;
      auto descriptor = descriptors.find(output);
      std::optional<unsigned> width =
          descriptor == descriptors.end()
              ? std::nullopt
              : sim::getPackedWidth(descriptor->second.type);
      bool wholeCoverage =
          width && llvm::all_of(drivers, [&](const auto &driver) {
            return driver.path == output && driver.drivenLow == 0 &&
                   driver.drivenWidth == *width;
          });
      bool strengthPair = drivers.size() == 2 && drivers[0].strengthBank &&
                          drivers[1].strengthBank &&
                          drivers[0].strengthBank != drivers[1].strengthBank;
      if (!wholeCoverage || (drivers.size() != 1 && !strengthPair))
        continue;
      auto inserted = wholeDriverActors.try_emplace(output, entry.first);
      if (!inserted.second && inserted.first->second != entry.first)
        ambiguousWholeDrivers.insert(output);
    }
  for (StringRef output : ambiguousWholeDrivers.keys())
    wholeDriverActors.erase(output);

  struct TimingDriverSpan {
    Operation *unit;
    std::optional<uint64_t> nodeID;
    uint64_t low;
    uint64_t width;
    bool procedural = false;
  };
  llvm::StringMap<StringRef> sdfTerminalNames;
  if (!runtimeSDFCalls.empty())
    for (const auto &entry : semanticSymbols) {
      Operation *symbol = entry.second;
      if (isa<semantic::SVNetSymbolOp, semantic::SVVariableSymbolOp>(symbol))
        sdfTerminalNames.try_emplace(getHierarchyName(symbol),
                                     getDebugName(symbol));
    }
  auto addSDFDelayCells = [&](const SimpleTimingPath &path, Operation *driver,
                              ArrayRef<int64_t> delays) -> LogicalResult {
    if (runtimeSDFCalls.empty() || path.inputs.size() != 1)
      return success();
    auto declaration = path.declaration;
    auto body =
        declaration->getParentOfType<semantic::SVInstanceBodySymbolOp>();
    if (!body)
      return success();
    StringRef instance = getHierarchyName(body);
    auto cellType = sim::get<sim::metadata::VpiDefinitionName>(body);
    auto precision = body->getAttrOfType<IntegerAttr>("time_precision_fs");
    StringRef input = sdfTerminalNames.lookup(path.inputs.front().path);
    StringRef output = sdfTerminalNames.lookup(path.output.path);
    if (instance.empty() || !cellType || !precision || input.empty() ||
        output.empty())
      return success();
    SmallVector<std::pair<Operation *, StringRef>, 2> callers;
    for (auto call : runtimeSDFCalls) {
      auto scope = call.getSdfRuntimeAttr().getAs<StringAttr>("scope");
      if (!scope)
        return call.emitOpError("missing runtime SDF annotation root");
      StringRef relative = instance;
      if (relative.consume_front(scope.getValue()) &&
          (relative.empty() || relative.consume_front(".")))
        callers.emplace_back(call, relative);
    }
    if (callers.empty())
      return success();
    // When the driver updates several output nets its single delay bank
    // cannot represent different delays for those outputs.
    auto outputs = continuousDrivers.find(driver);
    if (outputs == continuousDrivers.end() ||
        !llvm::all_of(outputs->second, [&](const DriverInfo &output) {
          return output.path == path.output.path;
        }))
      return success();
    const auto expanded =
        timing::expandGateDelays(delays.data(), delays.size());
    SmallVector<int64_t, 3> cells;
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToEnd(&design.getBody().front());
    for (auto [slot, fs] : llvm::enumerate(expanded)) {
      if (nextStorageId > INT64_MAX || fs < 0 ||
          uint64_t(fs) % designPrecisionFs)
        return declaration.emitOpError("invalid runtime SDF path delay");
      std::string name =
          (path.output.path + ".$sdf_delay_" + Twine(slot)).str();
      if (descriptors.contains(name))
        return declaration.emitOpError(
            "SDF delay cell has no unique storage");
      uint64_t id = nextStorageId++;
      Type type = builder.getI64Type();
      uint64_t scope = getScopeId(driver);
      DescriptorInfo cell{DescriptorInfo::Kind::Storage, id, scope, type,
                          sim::NetResolutionKind::Wire};
      cell.rootType = type;
      descriptors[name] = cell;
      auto storage = sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(declaration), id, scope, type,
          sim::Lifetime::Design, builder.getStringAttr(name),
          builder.getStringAttr("__talos_sdf_delay_cell"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
      sim::set<sim::metadata::InitialValue>(
          storage, builder.getI64IntegerAttr(uint64_t(fs) / designPrecisionFs));
      sim::mark<sim::metadata::SdfDelayCell>(storage);
      sim::mark<sim::metadata::InternalState>(storage);
      sdfDelayCaptures[driver].push_back({name, cell});
      cells.push_back(id);
    }
    auto ids = builder.getDenseI64ArrayAttr(cells);
    sdfDelayCells[driver] = ids;
    for (auto [call, relative] : callers)
      sdfCallTargets[call].push_back(builder.getDictionaryAttr({
          builder.getNamedAttr("instance", builder.getStringAttr(relative)),
          builder.getNamedAttr("cell_type", cellType),
          builder.getNamedAttr("input", builder.getStringAttr(input)),
          builder.getNamedAttr("output", builder.getStringAttr(output)),
          builder.getNamedAttr("precision", precision),
          builder.getNamedAttr("cells", ids),
      }));
    return success();
  };
  llvm::DenseMap<Operation *, llvm::StringMap<int32_t>> frozenTimingGroups;
  for (auto &entry : simpleTimingPaths) {
    StringRef output = entry.getKey();
    SmallVectorImpl<SimpleTimingPath> &paths = entry.getValue();
    SimpleTimingPath &path = paths.front();
    if (llvm::any_of(paths, [&](const SimpleTimingPath &candidate) {
          return candidate.output.rootWidth != path.output.rootWidth;
        })) {
      emitError(getSemanticLocation(path.declaration))
          << "specify paths to one output disagree on its root width";
      invalid = true;
      continue;
    }
    bool hasEdgeSensitive = llvm::any_of(
        paths, [](const SimpleTimingPath &p) { return p.edgeSensitive; });

    SmallVector<TimingDriverSpan> spans;
    for (auto &drivers : continuousDrivers) {
      SmallVector<const DriverInfo *> matching;
      for (const DriverInfo &driver : drivers.second)
        if (driver.path == output)
          matching.push_back(&driver);
      while (!matching.empty()) {
        const DriverInfo &first = *matching.pop_back_val();
        SmallVector<const DriverInfo *> equivalent{&first};
        llvm::erase_if(matching, [&](const DriverInfo *candidate) {
          bool same = candidate->drivenLow == first.drivenLow &&
                      candidate->drivenWidth == first.drivenWidth &&
                      candidate->nodeId == first.nodeId;
          if (same)
            equivalent.push_back(candidate);
          return same;
        });
        bool strengthPair =
            equivalent.size() == 2 && equivalent[0]->strengthBank &&
            equivalent[1]->strengthBank &&
            equivalent[0]->strengthBank != equivalent[1]->strengthBank;
        if (equivalent.size() != 1 && !strengthPair) {
          emitError(getSemanticLocation(path.declaration))
              << "specify path destination has an ambiguous continuous "
                 "driver span";
          invalid = true;
          break;
        }
        spans.push_back(
            {drivers.first, first.nodeId, first.drivenLow, first.drivenWidth});
      }
      if (invalid)
        break;
    }
    bool sawProceduralWriter = false;
    bool sawContinuousStorageWriter = false;
    // IEEE 1800-2023 30.4.1 allows a variable as the destination of any module
    // path. With no continuous driver, its procedural writers are the drivers.
    if (hasEdgeSensitive || spans.empty()) {
      auto descriptor = descriptors.find(output);
      bool directStorage =
          descriptor != descriptors.end() &&
          descriptor->second.kind == DescriptorInfo::Kind::Storage;
      for (Operation *source : sourceUnits) {
        bool procedural = isa<semantic::SVProceduralBlockSymbolOp>(source);
        bool continuous = isa<semantic::SVContinuousAssignSymbolOp>(source);
        if (!procedural && !continuous)
          continue;
        source->walk([&](Operation *nested) {
          auto referenced =
              nested->getAttrOfType<StringAttr>("referenced_path");
          if (!isa<semantic::SVNamedValueExpressionOp,
                   semantic::SVHierarchicalValueExpressionOp>(nested) ||
              !referenced || referenced.getValue() != output ||
              !isWrittenResolutionReference(nested))
            return;
          sawProceduralWriter |= procedural;
          sawContinuousStorageWriter |= continuous && directStorage;
          if (!procedural || !directStorage)
            return;
          auto nodeID = nested->getAttrOfType<IntegerAttr>("node_id");
          if (!nodeID || nodeID.getInt() < 0)
            return;
          spans.push_back({source, nodeID.getValue().getZExtValue(), 0,
                           path.output.rootWidth, true});
        });
      }
      if (sawProceduralWriter &&
          (sawContinuousStorageWriter || (!directStorage && !spans.empty()))) {
        emitError(getSemanticLocation(path.declaration))
            << "edge-sensitive specify path destination mixes continuous and "
               "procedural writers";
        invalid = true;
      }
    }
    if (invalid)
      continue;
    if (spans.empty()) {
      if (hasEdgeSensitive)
        emitError(getSemanticLocation(path.declaration))
            << "edge-sensitive specify path output has no executable "
               "continuous driver or direct procedural writer";
      else
        emitError(getSemanticLocation(path.declaration))
            << "simple specify path output has no continuous driver";
      invalid = true;
      continue;
    }

    bool proceduralSpans = spans.front().procedural;
    if (llvm::any_of(spans, [&](const TimingDriverSpan &span) {
          return span.procedural != proceduralSpans;
        })) {
      emitError(getSemanticLocation(path.declaration))
          << "edge-sensitive specify path destination mixes continuous and "
             "procedural writers";
      invalid = true;
      continue;
    }
    // Every bit named by every path must have one logical owner.  Advance by
    // span endpoints instead of visiting individual bits, so wide packed
    // destinations remain compile-time constant work per driver span.
    for (const SimpleTimingPath &candidate : paths) {
      if (proceduralSpans)
        continue;
      uint64_t next = candidate.output.low;
      uint64_t end = next + candidate.output.width;
      while (next != end) {
        const TimingDriverSpan *owner = nullptr;
        uint64_t ownerEnd = end;
        for (const TimingDriverSpan &span : spans) {
          uint64_t spanEnd = span.low + span.width;
          if (span.low <= next && next < spanEnd) {
            if (owner) {
              emitError(getSemanticLocation(candidate.declaration))
                  << "specify path destination has overlapping continuous "
                     "drivers";
              invalid = true;
              break;
            }
            owner = &span;
            ownerEnd = std::min(end, spanEnd);
          }
          if (next < span.low)
            ownerEnd = std::min(ownerEnd, span.low);
        }
        if (invalid)
          break;
        if (!owner) {
          emitError(getSemanticLocation(candidate.declaration))
              << "specify path destination is not completely driven";
          invalid = true;
          break;
        }
        next = ownerEnd;
      }
      if (invalid)
        break;
    }
    if (invalid)
      continue;

    llvm::StringSet<> driverInputs;
    bool hasSimplePath = false;
    for (const SimpleTimingPath &candidate : paths)
      if (!candidate.edgeSensitive) {
        hasSimplePath = true;
        for (const TimingTerminal &input : candidate.inputs)
          driverInputs.insert(input.path);
      }
    bool identicalDelays =
        llvm::all_of(paths, [&](const SimpleTimingPath &candidate) {
          return candidate.delays == path.delays;
        });
    bool hasStateDependent = llvm::any_of(paths, [](const SimpleTimingPath &p) {
      return p.condition || p.ifnone;
    });
    enum class DirectInputMatch { Missing, Exact, Superset };
    llvm::DenseMap<Operation *, DirectInputMatch> directInputMatches;
    auto classifyDirectInputs = [&](Operation *unit) {
      auto cached = directInputMatches.find(unit);
      if (cached != directInputMatches.end())
        return cached->second;
      llvm::StringSet<> referencedPaths;
      for (Operation *root : getDriverDependencyRoots(unit))
        root->walk([&](Operation *nested) {
          if (auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path"))
            referencedPaths.insert(referenced.getValue());
        });
      bool containsAll = referencedPaths.size() >= driverInputs.size();
      if (containsAll)
        for (StringRef input : driverInputs.keys())
          containsAll &= referencedPaths.contains(input);
      DirectInputMatch match = DirectInputMatch::Missing;
      if (containsAll)
        match = referencedPaths.size() == driverInputs.size()
                    ? DirectInputMatch::Exact
                    : DirectInputMatch::Superset;
      directInputMatches.try_emplace(unit, match);
      return match;
    };
    auto hasExactInputs = [&](Operation *unit, bool allowTransitive) {
      // Clause 30.4.3 explicitly makes an edge path's arbitrary data-source
      // expression irrelevant to propagation and events. Its functional
      // destination actor therefore needs no dependency relationship to the
      // path source or the preserved metadata expression.
      if (!hasSimplePath)
        return true;
      DirectInputMatch direct = classifyDirectInputs(unit);
      if (direct == DirectInputMatch::Exact)
        return true;
      if (direct == DirectInputMatch::Superset || !allowTransitive)
        return false;
      llvm::StringSet<> transitiveInputs;
      llvm::DenseSet<Operation *> activeDrivers;
      std::function<bool(Operation *)> collect = [&](Operation *driverUnit) {
        if (!activeDrivers.insert(driverUnit).second)
          return false;
        bool valid = true;
        for (Operation *root : getDriverDependencyRoots(driverUnit))
          root->walk([&](Operation *nested) {
            if (!valid)
              return;
            auto referenced =
                nested->getAttrOfType<StringAttr>("referenced_path");
            if (!referenced)
              return;
            StringRef referencedPath = referenced.getValue();
            if (driverInputs.contains(referencedPath)) {
              transitiveInputs.insert(referencedPath);
              return;
            }
            auto driver = wholeDriverActors.find(referencedPath);
            if (driver == wholeDriverActors.end() || !collect(driver->second)) {
              transitiveInputs.insert(referencedPath);
              valid = false;
            }
          });
        activeDrivers.erase(driverUnit);
        return valid;
      };
      bool exact =
          collect(unit) && transitiveInputs.size() == driverInputs.size();
      if (exact)
        for (StringRef input : driverInputs.keys())
          exact &= transitiveInputs.contains(input);
      return exact;
    };
    auto observesAllPathInputsDirectly = [&](Operation *unit) {
      // Extra functional dependencies are safe in the masked plan: a wake
      // with no changed path source has an empty active mask and publishes
      // immediately. A missing path dependency is not safe because its
      // snapshot would remain stale until an unrelated later wake.
      return !hasSimplePath ||
             classifyDirectInputs(unit) != DirectInputMatch::Missing;
    };
    auto hasDelayedEdgeDependency = [&](Operation *unit) {
      auto isLiteralZeroDelay = [&](Operation *operation) {
        auto delay = dyn_cast<semantic::SVDelayControlOp>(operation);
        SmallVector<Operation *> children =
            delay ? getChildren(delay) : SmallVector<Operation *>{};
        auto literal =
            children.size() == 1
                ? dyn_cast<semantic::SVIntegerLiteralOp>(children.front())
                : semantic::SVIntegerLiteralOp{};
        if (!literal)
          return false;
        FailureOr<ParsedConstant> value = parseSVInteger(
            literal.getConstantValue(), 64, getSemanticLocation(literal));
        return succeeded(value) && value->unknown.isZero() &&
               value->value.isZero();
      };
      llvm::StringSet<> referencedPaths;
      for (Operation *root : getDriverDependencyRoots(unit))
        root->walk([&](Operation *nested) {
          if (auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path"))
            referencedPaths.insert(referenced.getValue());
        });
      for (StringRef referenced : referencedPaths.keys()) {
        auto descriptor = descriptors.find(referenced);
        if (descriptor != descriptors.end() && descriptor->second.delayedNet)
          return true;
      }
      for (Operation *source : sourceUnits) {
        if (!isa<semantic::SVProceduralBlockSymbolOp>(source))
          continue;
        bool touchesDependency = false;
        bool containsDelay = false;
        source->walk([&](Operation *nested) {
          if (auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path"))
            touchesDependency |=
                referencedPaths.contains(referenced.getValue());
          containsDelay |= (isa<semantic::SVDelayControlOp>(nested) &&
                            !isLiteralZeroDelay(nested)) ||
                           isa<semantic::SVDelay3ControlOp,
                               semantic::SVOneStepDelayControlOp,
                               semantic::SVCycleDelayControlOp>(nested);
        });
        if (touchesDependency && containsDelay)
          return true;
      }
      return false;
    };

    bool allWholeTerminals = llvm::all_of(paths, [](const SimpleTimingPath &p) {
      return p.output.isWhole() &&
             llvm::all_of(p.inputs,
                          [](const TimingTerminal &t) { return t.isWhole(); });
    });
    bool hasExplicitDriverDelay =
        llvm::any_of(spans, [](const TimingDriverSpan &span) {
          return !span.procedural &&
                 (span.unit->hasAttr("delay_fs") ||
                  getRuntimePropagationDelay(span.unit));
        });
    bool defaultPulsePolicy =
        llvm::all_of(paths, [](const SimpleTimingPath &p) {
          return p.pulseRejectLimits == p.delays &&
                 p.pulseErrorLimits == p.delays && !p.pulseOnDetect &&
                 !p.pulseShowCancelled;
        });
    if (spans.size() == 1 && spans.front().low == 0 &&
        spans.front().width == path.output.rootWidth && allWholeTerminals &&
        !hasStateDependent && !hasEdgeSensitive && path.delays.size() <= 3 &&
        !getRuntimePropagationDelay(spans.front().unit) && defaultPulsePolicy &&
        (paths.size() == 1 || identicalDelays) &&
        hasExactInputs(spans.front().unit,
                       identicalDelays && !hasStateDependent)) {
      // IEEE 1800-2023 30.6: of a path's delay and the distributed delay on
      // that path, the larger is used. The driver's delay is the distributed
      // delay here, for each of the rise, fall and turn-off transitions
      // (28.16).
      auto transitions = [](ArrayRef<int64_t> delays) {
        return timing::expandGateDelays(delays.data(), delays.size());
      };
      SmallVector<int64_t, 3> effective(path.delays.begin(), path.delays.end());
      if (auto distributed = spans.front().unit->getAttrOfType<DenseI64ArrayAttr>(
              "delay_fs");
          distributed && !distributed.empty()) {
        std::array<int64_t, 3> larger = transitions(path.delays);
        std::array<int64_t, 3> driver = transitions(distributed.asArrayRef());
        effective.clear();
        for (auto [own, other] : llvm::zip_equal(larger, driver))
          effective.push_back(std::max(own, other));
      }
      spans.front().unit->setAttr("delay_fs",
                                  builder.getDenseI64ArrayAttr(effective));
      mergedPathDrivers.insert(spans.front().unit);
      if (paths.size() == 1 && !hasExplicitDriverDelay &&
          failed(addSDFDelayCells(path, spans.front().unit, effective)))
        invalid = true;
      continue;
    }
    if (hasExplicitDriverDelay) {
      emitError(getSemanticLocation(path.declaration))
          << "combining a state-dependent, edge-sensitive or partial specify "
             "path with an explicitly delayed driver is not executable yet";
      invalid = true;
      continue;
    }

    struct ProceduralWakeClassification {
      int32_t kind = 0;
      bool ambiguousSourceControl = false;
      Operation *monitorPrimary = nullptr;
    };
    auto classifyProceduralWake = [&](const TimingDriverSpan &span,
                                      const SimpleTimingPath &candidate) {
      ProceduralWakeClassification result;
      auto procedure = cast<semantic::SVProceduralBlockSymbolOp>(span.unit);
      // An implicit-sensitive process is sampled only when every path source
      // is an actual dependency of the process. Otherwise a later, unrelated
      // wake could compare against a stale source snapshot. IEEE 1800-2023
      // 9.4.2.2 gives always @* the sensitivity always_comb has (9.2.2.2.1):
      // every variable it reads.
      auto implicitWake = [&]() {
        ProceduralWakeClassification wake;
        llvm::StringSet<> dependencies;
        span.unit->walk([&](Operation *nested) {
          if (auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path");
              referenced && !isWrittenResolutionReference(nested))
            dependencies.insert(referenced.getValue());
        });
        bool observesEverySource =
            llvm::all_of(candidate.inputs, [&](const TimingTerminal &input) {
              return dependencies.contains(input.path);
            });
        wake.kind = observesEverySource ? 2 : 0;
        return wake;
      };
      if (procedure.getProcedureKind() ==
              semantic::SVProceduralBlockKind::AlwaysComb ||
          procedure.getProcedureKind() ==
              semantic::SVProceduralBlockKind::AlwaysLatch)
        return implicitWake();

      std::function<Operation *(Operation *)> leadingStatement =
          [&](Operation *statement) -> Operation * {
        if (!isa<semantic::SVBlockStatementOp, semantic::SVStatementListOp>(
                statement))
          return statement;
        SmallVector<Operation *> children = getChildren(statement);
        return children.empty() ? nullptr : leadingStatement(children.front());
      };
      SmallVector<Operation *> body = getChildren(span.unit);
      Operation *leading =
          body.empty() ? nullptr : leadingStatement(body.front());
      SmallVector<Operation *> timedChildren =
          leading ? getChildren(leading) : SmallVector<Operation *>{};
      if (timedChildren.empty())
        return result;
      if (isa<semantic::SVImplicitEventControlOp>(timedChildren.front()))
        return implicitWake();
      // IEEE 1800-2017 9.4.2 and 30.4.3: a procedural control may wake
      // more often than the declared module-path edge, but it must cover
      // every transition that can activate that path. Keep this lattice
      // explicit so broader controls use snapshot qualification without an
      // observer, while narrower controls remain diagnosed.
      auto eventCoversPathEdge = [&](int32_t eventEdge) {
        if (candidate.edgeIdentifier == 0)
          return eventEdge == 0;
        if (candidate.edgeIdentifier == 1)
          return eventEdge == 0 || eventEdge == 1 || eventEdge == 3;
        if (candidate.edgeIdentifier == 2)
          return eventEdge == 0 || eventEdge == 2 || eventEdge == 3;
        return eventEdge == 0 || eventEdge == 3;
      };
      auto eventExactlyMatchesPathEdge = [&](int32_t eventEdge) {
        return candidate.edgeIdentifier == eventEdge;
      };
      if (auto list =
              dyn_cast<semantic::SVEventListControlOp>(timedChildren.front())) {
        for (Operation *member : getChildren(list)) {
          auto event = dyn_cast<semantic::SVSignalEventControlOp>(member);
          SmallVector<Operation *> eventChildren =
              event ? getChildren(event) : SmallVector<Operation *>{};
          Operation *primary =
              eventChildren.empty() ? nullptr : eventChildren.front();
          auto directPath =
              primary ? primary->getAttrOfType<StringAttr>("referenced_path")
                      : StringAttr{};
          bool directNamed =
              isa_and_nonnull<semantic::SVNamedValueExpressionOp,
                              semantic::SVHierarchicalValueExpressionOp>(
                  primary);
          int32_t eventEdge =
              event ? static_cast<int32_t>(event.getEdgeKind()) : -1;
          bool edgeMatches = eventCoversPathEdge(eventEdge);
          if (event && candidate.inputs.size() == 1 &&
              candidate.inputs.front().isWhole() && directNamed && directPath &&
              directPath.getValue() == candidate.inputs.front().path &&
              edgeMatches) {
            // IEEE 1800-2017 30.4 qualifies a module path from the declared
            // source transition. Snapshot-on-wake is exact for an event list
            // because the source is itself an independently observed member;
            // wakes from other members produce an empty difference mask.
            result.kind = 2;
            return result;
          }
          bool derivedSource = false;
          if (primary && candidate.inputs.size() == 1)
            primary->walk([&](Operation *nested) {
              auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path");
              derivedSource |= referenced && referenced.getValue() ==
                                                 candidate.inputs.front().path;
            });
          if (derivedSource && !isAddressableExpression(primary)) {
            // IEEE 1800-2017 9.4.2 reevaluates a computed primary for each
            // constituent dependency. Monitor the Clause 30.4 source there
            // even when the derived value itself does not wake the writer.
            result.kind = 2;
            result.monitorPrimary = primary;
            return result;
          }
        }
        return result;
      }
      auto event =
          dyn_cast<semantic::SVSignalEventControlOp>(timedChildren.front());
      SmallVector<Operation *> eventChildren =
          event ? getChildren(event) : SmallVector<Operation *>{};
      Operation *primary =
          eventChildren.empty() ? nullptr : eventChildren.front();
      auto directPath =
          primary ? primary->getAttrOfType<StringAttr>("referenced_path")
                  : StringAttr{};
      bool directNamed =
          isa_and_nonnull<semantic::SVNamedValueExpressionOp,
                          semantic::SVHierarchicalValueExpressionOp>(primary);
      int32_t eventEdge =
          event ? static_cast<int32_t>(event.getEdgeKind()) : -1;
      bool sameDirectSource =
          event && candidate.inputs.size() == 1 &&
          candidate.inputs.front().isWhole() && directNamed && directPath &&
          directPath.getValue() == candidate.inputs.front().path;
      bool exactWake =
          sameDirectSource && eventExactlyMatchesPathEdge(eventEdge);
      result.kind = exactWake                                            ? 1
                    : sameDirectSource && eventCoversPathEdge(eventEdge) ? 2
                                                                         : 0;
      timedChildren.front()->walk([&](Operation *nested) {
        auto referenced = nested->getAttrOfType<StringAttr>("referenced_path");
        if (referenced && candidate.inputs.size() == 1 &&
            referenced.getValue() == candidate.inputs.front().path)
          result.ambiguousSourceControl = true;
      });
      result.ambiguousSourceControl &= !sameDirectSource;
      if (result.ambiguousSourceControl) {
        // IEEE 1800-2017 30.4 qualifies from the declared source transition,
        // not from a later change of the derived control. Clause 9.4.2 gives
        // an outlined computed primary an independent reevaluation on every
        // constituent dependency, so it can retain exact source qualification.
        if (primary && !isAddressableExpression(primary)) {
          result.kind = 2;
          result.monitorPrimary = primary;
        } else {
          result.kind = 0;
        }
      }
      return result;
    };

    // At least one direct writer must observe each edge path exactly. Other
    // writers of the same storage are retained as explicit cancellation-only
    // sites so an unqualified procedural write can override a pending path.
    for (const SimpleTimingPath &candidate : paths) {
      bool hasProceduralSpan = false;
      bool hasQualifyingWake = false;
      for (const TimingDriverSpan &span : spans) {
        uint64_t begin = std::max(span.low, candidate.output.low);
        uint64_t end = std::min(span.low + span.width,
                                candidate.output.low + candidate.output.width);
        if (begin >= end || !span.procedural)
          continue;
        auto procedure = cast<semantic::SVProceduralBlockSymbolOp>(span.unit);
        if (procedure.getProcedureKind() ==
                semantic::SVProceduralBlockKind::Initial ||
            procedure.getProcedureKind() ==
                semantic::SVProceduralBlockKind::Final)
          continue;
        hasProceduralSpan = true;
        ProceduralWakeClassification wake =
            classifyProceduralWake(span, candidate);
        hasQualifyingWake |= wake.kind == 1 || wake.kind == 2;
      }
      if (invalid)
        break;
      if (hasProceduralSpan && !hasQualifyingWake) {
        emitError(getSemanticLocation(candidate.declaration))
            << (candidate.edgeSensitive ? "edge-sensitive " : "simple ")
            << "procedural specify path source is not "
               "observed by a direct event control or implicit sensitivity";
        invalid = true;
        break;
      }
    }
    if (invalid)
      continue;

    llvm::DenseSet<Operation *> validatedUnits;
    for (const TimingDriverSpan &span : spans) {
      bool used = llvm::any_of(paths, [&](const SimpleTimingPath &candidate) {
        uint64_t begin = std::max(span.low, candidate.output.low);
        uint64_t end = std::min(span.low + span.width,
                                candidate.output.low + candidate.output.width);
        return begin < end;
      });
      if (!used)
        continue;
      if (!span.nodeID) {
        emitError(getSemanticLocation(path.declaration))
            << "split specify path driver has no stable lvalue identity";
        invalid = true;
        break;
      }
      if (span.procedural) {
        bool invalidWakeShape = false;
        std::function<Operation *(Operation *)> leadingStatement =
            [&](Operation *statement) -> Operation * {
          if (!isa<semantic::SVBlockStatementOp, semantic::SVStatementListOp>(
                  statement))
            return statement;
          SmallVector<Operation *> children = getChildren(statement);
          return children.empty() ? nullptr
                                  : leadingStatement(children.front());
        };
        SmallVector<Operation *> procedureChildren = getChildren(span.unit);
        Operation *leading = procedureChildren.empty()
                                 ? nullptr
                                 : leadingStatement(procedureChildren.front());
        auto procedure = cast<semantic::SVProceduralBlockSymbolOp>(span.unit);
        if (procedure.getProcedureKind() ==
                semantic::SVProceduralBlockKind::Initial ||
            procedure.getProcedureKind() ==
                semantic::SVProceduralBlockKind::Final) {
          emitError(getSemanticLocation(path.declaration))
              << "edge-sensitive specify path requires a recurring direct "
                 "procedural destination writer";
          invalid = true;
          break;
        }
        bool implicit = procedure.getProcedureKind() ==
                            semantic::SVProceduralBlockKind::AlwaysComb ||
                        procedure.getProcedureKind() ==
                            semantic::SVProceduralBlockKind::AlwaysLatch;
        if (!implicit &&
            !isa_and_nonnull<semantic::SVTimedStatementOp>(leading))
          invalidWakeShape = true;
        span.unit->walk([&](semantic::SVTimedStatementOp timed) {
          if (timed == leading)
            return;
          SmallVector<Operation *> children = getChildren(timed);
          if (children.empty() ||
              !isa<semantic::SVDelayControlOp>(children.front()))
            invalidWakeShape = true;
        });
        if (invalidWakeShape) {
          emitError(getSemanticLocation(path.declaration))
              << "edge-sensitive procedural specify path requires one outer "
                 "wake point; nested event controls are not executable yet";
          invalid = true;
          break;
        }
        // A delayed direct writer retains its qualification time in the
        // coroutine frame. Lowering subtracts the elapsed procedural delay
        // from the module-path delay (IEEE 1800-2017 30.4-30.5).
      }
      if (!span.procedural && hasEdgeSensitive &&
          hasDelayedEdgeDependency(span.unit)) {
        emitError(getSemanticLocation(path.declaration))
            << "edge-sensitive specify path has an internally delayed "
               "destination dependency; same-time path qualification cannot "
               "be paired safely";
        invalid = true;
        break;
      }
      if (!span.procedural && validatedUnits.insert(span.unit).second &&
          !observesAllPathInputsDirectly(span.unit)) {
        emitError(getSemanticLocation(path.declaration))
            << "simple specify path driver must directly observe every "
               "declared whole input";
        invalid = true;
        break;
      }

      llvm::StringMap<std::string> snapshots;
      for (const SimpleTimingPath &candidate : paths)
        for (const TimingTerminal &input : candidate.inputs) {
          if (snapshots.count(input.path))
            continue;
          auto inputDescriptor = descriptors.find(input.path);
          Type snapshotType =
              inputDescriptor == descriptors.end()
                  ? Type{}
                  : sim::getPackedScalarType(inputDescriptor->second.type);
          std::optional<unsigned> descriptorWidth =
              inputDescriptor == descriptors.end()
                  ? std::nullopt
                  : sim::getPackedWidth(inputDescriptor->second.type);
          std::string snapshotPath =
              (output + ".$timing_path_snapshot_" + Twine(*span.nodeID) + "_" +
               Twine(snapshots.size()))
                  .str();
          if (!snapshotType || !descriptorWidth ||
              *descriptorWidth != input.rootWidth ||
              descriptors.count(snapshotPath) || nextStorageId == UINT64_MAX) {
            emitError(getSemanticLocation(candidate.declaration))
                << "specify path source has no unique packed snapshot";
            invalid = true;
            break;
          }
          uint64_t snapshotId = nextStorageId++;
          uint64_t scopeId = getScopeId(span.unit);
          DescriptorInfo snapshot{DescriptorInfo::Kind::Storage, snapshotId,
                                  scopeId, snapshotType,
                                  sim::NetResolutionKind::Wire};
          snapshot.rootType = snapshotType;
          descriptors[snapshotPath] = snapshot;
          sim::SimStorageDeclOp::create(
              builder, getSemanticLocation(candidate.declaration), snapshotId,
              scopeId, snapshotType, sim::Lifetime::Design,
              builder.getStringAttr(snapshotPath),
              builder.getStringAttr("__talos_timing_path_snapshot"),
              schedule::ComputeObservabilityKindAttr{},
              sim::VPITypeSemanticsAttr{});
          snapshots.try_emplace(input.path, std::move(snapshotPath));
        }
      if (invalid)
        break;

      llvm::StringMap<int32_t> &groups = frozenTimingGroups[span.unit];
      for (const SimpleTimingPath &candidate : paths) {
        uint64_t intersectionLow = std::max(span.low, candidate.output.low);
        uint64_t intersectionEnd =
            std::min(span.low + span.width,
                     candidate.output.low + candidate.output.width);
        if (intersectionLow >= intersectionEnd)
          continue;
        uint64_t intersectionWidth = intersectionEnd - intersectionLow;
        std::string groupKey;
        groupKey += Twine(output.size()).str();
        groupKey.push_back(':');
        groupKey += output;
        groupKey.push_back(';');
        groupKey += candidate.full ? "F;" : "P;";
        // IEEE 1800-2017 30.4.4.4 permits a simple ifnone path to be the
        // fallback for edge-sensitive conditional paths over the same
        // connection. Edge qualification therefore cannot participate in
        // the condition-group identity; terminal selections and connection
        // kind below still keep unrelated fallback sets disjoint.
        for (const TimingTerminal &input : candidate.inputs) {
          groupKey += Twine(input.path.size()).str();
          groupKey.push_back(':');
          groupKey += input.path;
          groupKey +=
              (":" + Twine(input.low) + ":" + Twine(input.width) + ";").str();
        }
        groupKey += ("->" + Twine(candidate.output.low) + ":" +
                     Twine(candidate.output.width))
                        .str();
        auto [group, inserted] =
            groups.try_emplace(groupKey, static_cast<int32_t>(groups.size()));
        (void)inserted;
        SmallVector<Attribute> inputAttrs;
        SmallVector<Attribute> snapshotAttrs;
        SmallVector<int64_t> inputLows;
        SmallVector<int64_t> inputWidths;
        SmallVector<int64_t> inputLsbs;
        for (const TimingTerminal &input : candidate.inputs) {
          uint64_t inputLow = input.low;
          uint64_t inputWidth = input.width;
          if (!candidate.full && !candidate.edgeSensitive) {
            inputLow += intersectionLow - candidate.output.low;
            inputWidth = intersectionWidth;
          }
          inputAttrs.push_back(builder.getStringAttr(input.path));
          snapshotAttrs.push_back(
              builder.getStringAttr(snapshots.lookup(input.path)));
          inputLows.push_back(static_cast<int64_t>(inputLow));
          inputWidths.push_back(static_cast<int64_t>(inputWidth));
          inputLsbs.push_back(static_cast<int64_t>(input.lsb));
        }
        StringAttr edgePendingPath;
        StringAttr edgeEpochPath;
        if (candidate.edgeSensitive) {
          if (span.width > UINT32_MAX) {
            emitError(getSemanticLocation(candidate.declaration))
                << "edge-sensitive specify path destination is too wide for "
                   "packed qualification state";
            invalid = true;
            break;
          }
          uint64_t stateIndex = frozenTimingRules[span.unit].size();
          std::string prefix = (output + ".$timing_path_edge_" +
                                Twine(*span.nodeID) + "_" + Twine(stateIndex))
                                   .str();
          auto addEdgeState = [&](StringRef suffix, Type type,
                                  StringRef debugName) -> StringAttr {
            std::string statePath = (Twine(prefix) + suffix).str();
            if (descriptors.count(statePath) || nextStorageId == UINT64_MAX)
              return {};
            uint64_t id = nextStorageId++;
            uint64_t scopeId = getScopeId(span.unit);
            DescriptorInfo descriptor{DescriptorInfo::Kind::Storage, id,
                                      scopeId, type,
                                      sim::NetResolutionKind::Wire};
            descriptor.rootType = type;
            descriptors[statePath] = descriptor;
            sim::SimStorageDeclOp::create(
                builder, getSemanticLocation(candidate.declaration), id,
                scopeId, type, sim::Lifetime::Design,
                builder.getStringAttr(statePath),
                builder.getStringAttr(debugName),
                schedule::ComputeObservabilityKindAttr{},
                sim::VPITypeSemanticsAttr{});
            return builder.getStringAttr(statePath);
          };
          edgePendingPath =
              addEdgeState(".$pending", builder.getIntegerType(span.width),
                           "__talos_timing_path_edge_pending");
          edgeEpochPath = addEdgeState(".$epoch", builder.getI64Type(),
                                       "__talos_timing_path_edge_epoch");
          if (!edgePendingPath || !edgeEpochPath) {
            emitError(getSemanticLocation(candidate.declaration))
                << "edge-sensitive specify path has no unique qualification "
                   "state";
            invalid = true;
            break;
          }
        }
        ArrayAttr inputs = builder.getArrayAttr(inputAttrs);
        ArrayAttr snapshotPaths = builder.getArrayAttr(snapshotAttrs);
        auto selection = sim::TimingPathSelectionAttr::get(
            context, builder.getDenseI64ArrayAttr(inputLows),
            builder.getDenseI64ArrayAttr(inputWidths),
            builder.getDenseI64ArrayAttr(inputLsbs), intersectionLow - span.low,
            intersectionWidth, span.width, candidate.full, *span.nodeID);
        sim::TimingPathEdgeAttr edge;
        if (candidate.edgeSensitive)
          edge = sim::TimingPathEdgeAttr::get(context, candidate.edgeIdentifier,
                                              candidate.edgePolarity,
                                              edgePendingPath, edgeEpochPath);
        std::optional<uint64_t> conditionNode;
        if (candidate.condition) {
          auto nodeID =
              candidate.condition->getAttrOfType<IntegerAttr>("node_id");
          if (!nodeID) {
            emitError(getSemanticLocation(candidate.declaration))
                << "conditional specify path condition has no stable node ID";
            invalid = true;
            break;
          }
          conditionNode = nodeID.getValue().getZExtValue();
        }
        auto condition = sim::TimingPathConditionAttr::get(
            context,
            candidate.condition ? sim::TimingPathConditionKind::If
            : candidate.ifnone  ? sim::TimingPathConditionKind::IfNone
                                : sim::TimingPathConditionKind::Unconditional,
            group->second, conditionNode, FlatSymbolRefAttr{}, ArrayAttr{});
        Operation *monitorPrimary = nullptr;
        sim::TimingPathProceduralAttr procedural;
        if (span.procedural) {
          auto descriptor = descriptors.find(output);
          ProceduralWakeClassification wake =
              classifyProceduralWake(span, candidate);
          monitorPrimary = wake.monitorPrimary;
          // Kind 3 is an explicit cancellation-only writer. It never performs
          // snapshot-based edge qualification; the path-level validation above
          // proves that another writer observes this source exactly.
          procedural = sim::TimingPathProceduralAttr::get(
              context, descriptor->second.id, wake.kind == 0 ? 3 : wake.kind,
              wake.monitorPrimary != nullptr);
        }
        // Delays and pulse limits stay in femtoseconds until the unit's
        // design precision is known.
        frozenTimingRules[span.unit].push_back(sim::TimingPathRuleAttr::get(
            context, inputs, snapshotPaths, candidate.polarity,
            builder.getDenseI64ArrayAttr(candidate.delays),
            builder.getDenseI64ArrayAttr(candidate.pulseRejectLimits),
            builder.getDenseI64ArrayAttr(candidate.pulseErrorLimits),
            candidate.pulseOnDetect, candidate.pulseShowCancelled, selection,
            edge, procedural, condition));
        if (monitorPrimary) {
          if (!edge) {
            emitError(getSemanticLocation(candidate.declaration))
                << "monitored procedural specify path has no edge "
                   "qualification state";
            invalid = true;
            break;
          }
          SmallVector<Attribute> monitorRules;
          if (auto existing = monitorPrimary->getAttrOfType<ArrayAttr>(
                  "talos.timing_path_monitor_rules"))
            llvm::append_range(monitorRules, existing.getValue());
          monitorRules.push_back(sim::TimingPathMonitorAttr::get(
              context, inputs, snapshotPaths, selection, edge, condition));
          monitorPrimary->setAttr("talos.timing_path_monitor_rules",
                                  builder.getArrayAttr(monitorRules));
        }
      }
      if (invalid)
        break;
    }
  }
  for (auto &entry : frozenTimingRules)
    entry.first->setAttr("talos.timing_path_rules",
                         builder.getArrayAttr(entry.second));
  if (invalid)
    return abort();

  // Static variable initialization precedes process execution, but established
  // simulators expose a declaration net's sole constant driver to those
  // initializers. Record only literal, full-net, single-driver cases. Folding
  // their reads preserves the continuous process itself, including its
  // time-zero transition for procedural listeners.
  llvm::DenseMap<uint64_t, unsigned> netDriverCounts;
  for (const auto &entry : continuousDrivers)
    for (const DriverInfo &driver : entry.second) {
      auto target = descriptors.find(driver.path);
      if (target != descriptors.end() &&
          target->second.kind == DescriptorInfo::Kind::Net)
        ++netDriverCounts[target->second.id];
    }
  for (Operation *source : sourceUnits) {
    auto net = dyn_cast<semantic::SVNetSymbolOp>(source);
    // A delayed declaration assignment has not driven the net when static
    // variable initialization runs, so its literal cannot seed that fold.
    if (!net || net->hasAttr("delay_fs") || getRuntimePropagationDelay(net))
      continue;
    SmallVector<Operation *> initializer = getNetInitializerExpressions(net);
    std::optional<StringRef> spelling =
        initializer.size() == 1 ? getConstantSpelling(initializer.front())
                                : std::nullopt;
    auto target = descriptors.find(getHierarchyName(net));
    auto drivers = continuousDrivers.find(net);
    if (!spelling || target == descriptors.end() ||
        target->second.kind != DescriptorInfo::Kind::Net ||
        netDriverCounts.lookup(target->second.id) != 1 ||
        drivers == continuousDrivers.end() || drivers->second.size() != 1)
      continue;
    std::optional<unsigned> width = sim::getPackedWidth(target->second.type);
    const DriverInfo &driver = drivers->second.front();
    if (!width || driver.drivenLow != 0 || driver.drivenWidth != *width)
      continue;
    staticLiteralNets.try_emplace(net, builder.getStringAttr(*spelling));
  }

  FailureOr<PreparedUnits> materializedUnits = materializeCodeUnitDeclarations(
      module, semanticRoot, sourceUnits, semanticSymbols, scopes, builder);
  if (failed(materializedUnits))
    return abort();
  preparedUnits = std::move(*materializedUnits);
  if (failed(materializeProceduralStatements(
          design, preparedUnits, semanticSymbols, assertions, builder)))
    return abort();
  if (failed(materializeScopedDeclarations(module, design, scopedDeclarations,
                                           builder)))
    return abort();
  // A declaration initializer has its own executable helper, but no source
  // activation. Retain its exact static object before inventorying its calls;
  // the runtime then derives the call's lexical scope from that declaration.
  if (preserveVPIMethodBindings)
    for (const PreparedUnit &unit : preparedUnits.units) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(unit.source);
      if (!isa<semantic::SVVariableSymbolOp>(unit.source) &&
          !(property &&
            property.getLifetime() == semantic::SVVariableLifetime::Static))
        continue;
      auto descriptor = descriptors.find(getHierarchyName(unit.source));
      if (descriptor == descriptors.end() ||
          descriptor->second.kind != DescriptorInfo::Kind::Storage) {
        emitError(getSemanticLocation(unit.source))
            << "static initializer has no exact source storage descriptor";
        return abort();
      }
      sim::SimVPIInitializerBindingOp::create(builder,
                                              getSemanticLocation(unit.source),
                                              unit.id, descriptor->second.id);
    }
  if (failed(materializeProceduralCalls(design, preparedUnits, semanticSymbols,
                                        builder)))
    return abort();
  if (preserveVPIMethodBindings &&
      failed(materializeVPIInterfaceDispatch(design, semanticRoot,
                                             preparedUnits, scopes, builder)))
    return abort();
  rootCodeUnitID = preparedUnits.rootID;
  SymbolTableCollection anchorSymbols;
  for (const PreparedUnit &unit : preparedUnits.units) {
    // Clocking blocks, sequences, properties, and other semantic objects may
    // have executable helper units, but those helpers are not the physical
    // identity of the corresponding VPI object.  Only task/function anchors
    // are represented by their actual code-unit declaration.
    auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
    if (!subroutine)
      continue;
    sim::EntryKind expectedKind =
        subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task
            ? sim::EntryKind::Task
            : sim::EntryKind::Function;
    if (unit.entryKind != expectedKind &&
        !subroutine.getIsDpiImport().value_or(false))
      continue;
    auto anchorRef = sim::get<sim::metadata::VpiAnchor>(unit.source);
    if (!anchorRef)
      continue;
    auto anchor = dyn_cast_or_null<sim::SimVPIObjectAnchorOp>(
        anchorSymbols.lookupSymbolIn(design, anchorRef));
    if (!anchor || anchor.getBackingAttr())
      continue;
    if (subroutine.getIsDpiImport().value_or(false)) {
      // The ABI thunk implements this exact source declaration but does not
      // replace its public identity. Frames resolve its source scope through
      // an explicit binding, independent of any particular caller.
      sim::SimVPICodeUnitScopeBindingOp::create(
          builder, getSemanticLocation(unit.source),
          builder.getI64IntegerAttr(unit.id), anchorRef);
      continue;
    }
    anchor.setBackingAttr(sim::VPIObjectBackingAttr::get(
        context, sim::VPIObjectBackingKind::CodeUnit,
        builder.getI64IntegerAttr(unit.id), FlatSymbolRefAttr{}));
  }

  // Create the root shell first. Its body is filled after all process shells
  // exist, so every spawn uses an immutable precomputed flat name.
  SmallVector<DictionaryAttr> rootArgAttrs{
      captureMetadata(builder, sim::CaptureKind::Context)};
  auto rootType =
      FunctionType::get(context, {sim::ContextType::get(context)}, {});
  SmallVector<NamedAttribute> rootAttrs{builder.getNamedAttr(
      "code_unit_id", builder.getI64IntegerAttr(rootCodeUnitID))};
  rootAttrs.push_back(builder.getNamedAttr(
      "home_region",
      sim::EventRegionAttr::get(context, sim::EventRegion::Active)));
  rootAttrs.push_back(builder.getNamedAttr(
      "domain",
      sim::ExecutionDomainAttr::get(context, sim::ExecutionDomain::Design)));
  rootInitializer = sim::SimFuncOp::create(
      builder, module.getLoc(), "__talos_root", rootType,
      sim::EntryKind::RootInitializer, rootAttrs, rootArgAttrs);

  // A constraint may call a side-effect-free function through a state object
  // (18.5.11, lrm-2023.txt:35533–35546). Keep that receiver and inventory
  // every implementation a virtual call could dispatch to.
  auto resolveConstraintHelperReceiver =
      [&](semantic::SVCallExpressionOp call,
          semantic::SVSubroutineSymbolOp target,
          Operation *receiver) -> FailureOr<RandomConstraintCallTarget> {
    auto type = receiver->getAttrOfType<TypeAttr>("semantic_type");
    auto handle = type ? dyn_cast<semantic::ClassHandleType>(type.getValue())
                       : semantic::ClassHandleType{};
    auto declaredClass =
        handle ? semanticClasses.find(handle.getClassName().getLeafReference())
               : semanticClasses.end();
    if (declaredClass == semanticClasses.end()) {
      emitError(getSemanticLocation(call))
          << "constraint instance function has no typed receiver";
      return failure();
    }
    if (!target.getIsVirtual().value_or(false) || call.getIsSuperClass())
      return RandomConstraintCallTarget{target, {target}};

    auto slot = virtualMethodSlots.find(target);
    if (slot == virtualMethodSlots.end() || slot->second == UINT32_MAX) {
      emitError(getSemanticLocation(call))
          << "constraint helper function has no virtual dispatch slot";
      return failure();
    }
    auto classes = getCompatibleConcreteClasses(declaredClass->second,
                                                "constraint helper dispatch");
    if (failed(classes))
      return failure();
    RandomConstraintCallTarget result{target, {}};
    for (const auto &candidate : *classes) {
      SmallVector<semantic::SVClassTypeOp> hierarchy;
      if (failed(collectClassHierarchy(candidate.classType, hierarchy,
                                       "constraint helper dispatch")))
        return failure();
      semantic::SVSubroutineSymbolOp method;
      for (semantic::SVClassTypeOp classType : llvm::reverse(hierarchy)) {
        for (Operation *member : getChildren(classType)) {
          auto override = getClassMethod(member);
          auto candidateSlot = virtualMethodSlots.find(override);
          if (override && candidateSlot != virtualMethodSlots.end() &&
              candidateSlot->second == slot->second) {
            method = override;
            break;
          }
        }
        if (method)
          break;
      }
      if (!method) {
        emitError(getSemanticLocation(call))
            << "constraint helper dispatch has no concrete method";
        return failure();
      }
      if (!llvm::is_contained(result.receiverMethods, method))
        result.receiverMethods.push_back(method);
    }
    if (result.receiverMethods.empty()) {
      emitError(getSemanticLocation(call))
          << "constraint helper dispatch has no concrete receiver class";
      return failure();
    }
    return result;
  };

  using EffectiveConstraintGroup =
      SmallVector<semantic::SVConstraintBlockSymbolOp, 2>;
  auto collectEffectiveConstraints =
      [&](ArrayRef<semantic::SVClassTypeOp> hierarchy,
          SmallVectorImpl<EffectiveConstraintGroup> &groups) {
        llvm::StringMap<unsigned> namedIndices;
        for (semantic::SVClassTypeOp classType : hierarchy) {
          for (Operation *member : getChildren(classType)) {
            auto constraint =
                dyn_cast<semantic::SVConstraintBlockSymbolOp>(member);
            if (!constraint)
              continue;
            std::optional<StringRef> name = constraint.getName();
            if (!name) {
              groups.push_back({constraint});
              continue;
            }
            auto [entry, inserted] = namedIndices.try_emplace(
                *name, static_cast<unsigned>(groups.size()));
            if (inserted) {
              groups.push_back({constraint});
              continue;
            }
            EffectiveConstraintGroup &group = groups[entry->second];
            if (!constraint.getIsExtends().value_or(false))
              group.clear();
            group.push_back(constraint);
          }
        }
      };
  // IEEE 1800-2023 18.9: every constraint block starts enabled and only
  // constraint_mode() can disable it. A named-block call reaches the effective
  // block of that name. A class-wide call reaches every block of an object
  // whose class derives from the receiver's static class: the blocks declared
  // in that class, its ancestors and its descendants.
  llvm::StringSet<> modeControlledBlockNames;
  llvm::SmallPtrSet<Operation *, 8> modeControlledClasses;
  llvm::SmallPtrSet<Operation *, 8> modeControlledAncestors;
  auto isConstraintModeFixed = [&](const EffectiveConstraintGroup &group) {
    return llvm::all_of(group, [&](semantic::SVConstraintBlockSymbolOp block) {
      std::optional<StringRef> name = block.getName();
      if (!name || modeControlledBlockNames.contains(*name))
        return false;
      auto owner =
          dyn_cast_or_null<semantic::SVClassTypeOp>(block->getParentOp());
      auto hierarchy =
          owner ? classHierarchyCache.find(owner) : classHierarchyCache.end();
      return hierarchy != classHierarchyCache.end() &&
             !modeControlledAncestors.contains(owner) &&
             llvm::none_of(hierarchy->second,
                           [&](semantic::SVClassTypeOp ancestor) {
                             return modeControlledClasses.contains(ancestor);
                           });
    });
  };
  auto collectStaticConstraintStorages =
      [&](ArrayRef<EffectiveConstraintGroup> groups,
          Location location) -> FailureOr<SmallVector<int64_t>> {
    SmallVector<int64_t> storages;
    storages.reserve(groups.size());
    for (const EffectiveConstraintGroup &group : groups) {
      semantic::SVConstraintBlockSymbolOp constraint =
          group.empty() ? semantic::SVConstraintBlockSymbolOp{} : group.back();
      if (!constraint || !constraint.getIsStatic().value_or(false)) {
        storages.push_back(-1);
        continue;
      }
      auto storage =
          sim::get<sim::metadata::StaticConstraintStorage>(constraint);
      if (!storage || storage.getValue().isNegative() ||
          storage.getValue().getActiveBits() > 63) {
        emitError(location)
            << "static constraint block has no valid shared mode storage";
        return failure();
      }
      storages.push_back(
          static_cast<int64_t>(storage.getValue().getZExtValue()));
    }
    return storages;
  };

  struct RandomDomainPattern {
    APInt mask;
    APInt value;
  };
  struct RandomSubdomain {
    uint64_t offset;
    uint64_t width;
    SmallVector<RandomDomainPattern> patterns;
  };
  // A random property's finite domains, or null when every value is allowed.
  auto randomDomains = [&](ArrayRef<RandomSubdomain> domains) -> ArrayAttr {
    if (domains.empty())
      return {};
    SmallVector<Attribute> result;
    for (const RandomSubdomain &domain : domains) {
      unsigned patternWidth = std::max<uint64_t>(64, domain.width);
      Type patternType = builder.getIntegerType(patternWidth);
      SmallVector<Attribute> patterns;
      for (const RandomDomainPattern &pattern : domain.patterns)
        patterns.push_back(sim::RandomPatternAttr::get(
            context,
            builder.getIntegerAttr(patternType,
                                   pattern.mask.zextOrTrunc(patternWidth)),
            builder.getIntegerAttr(patternType,
                                   pattern.value.zextOrTrunc(patternWidth))));
      result.push_back(
          sim::RandomDomainAttr::get(context, domain.offset, domain.width,
                                     builder.getArrayAttr(patterns)));
    }
    return builder.getArrayAttr(result);
  };
  llvm::DenseMap<Type, SmallVector<APInt>> enumValues;
  llvm::DenseMap<Type, ArrayAttr> frozenEnumDomains;
  llvm::DenseSet<Type> ambiguousFrozenEnumDomains;
  if (auto domains = module->getAttrOfType<ArrayAttr>("talos.enum_domains")) {
    for (Attribute attribute : domains) {
      auto domain = dyn_cast<DictionaryAttr>(attribute);
      auto type = domain ? domain.getAs<TypeAttr>("type") : TypeAttr();
      auto values = domain ? domain.getAs<ArrayAttr>("values") : ArrayAttr();
      if (!type || !isa<semantic::EnumType>(type.getValue()) || !values) {
        module.emitError("invalid frozen enum domain inventory");
        signalPassFailure();
        return;
      }
      auto [entry, inserted] =
          frozenEnumDomains.try_emplace(type.getValue(), values);
      // Semantic display names can collide across compilation units. Do not
      // reject unrelated non-random enum uses, or select one domain silently.
      if (!inserted && entry->second != values)
        ambiguousFrozenEnumDomains.insert(type.getValue());
    }
  }
  module->removeAttr("talos.enum_domains");

  auto widthMask = [](uint64_t width) {
    return width ? APInt::getAllOnes(static_cast<unsigned>(width))
                 : APInt(1, 0);
  };
  constexpr size_t maxRandomDomainPatterns = 4096;
  std::function<FailureOr<SmallVector<RandomDomainPattern>>(Type, Location)>
      buildWholeDomain;
  buildWholeDomain =
      [&](Type type,
          Location location) -> FailureOr<SmallVector<RandomDomainPattern>> {
    std::optional<uint64_t> width = getSemanticBitstreamWidth(type);
    if (!width || *width == 0 || *width > UINT32_MAX)
      return failure();
    if (auto enumeration = dyn_cast<semantic::EnumType>(type)) {
      if (ambiguousFrozenEnumDomains.contains(enumeration)) {
        emitError(location)
            << "random enum domain has conflicting source type identities";
        return failure();
      }
      auto found = enumValues.find(enumeration);
      if (found == enumValues.end()) {
        auto declaration = enumDeclarations.find(enumeration);
        auto frozen = frozenEnumDomains.find(enumeration);
        if ((declaration == enumDeclarations.end() &&
             frozen == frozenEnumDomains.end()) ||
            *width == 0) {
          emitError(location)
              << "random enum domain has no declaration inventory";
          return failure();
        }
        SmallVector<APInt> values;
        SmallVector<std::pair<Attribute, Location>> enumerators;
        if (frozen != frozenEnumDomains.end()) {
          for (Attribute value : frozen->second)
            enumerators.emplace_back(value, location);
        } else {
          for (Operation *child : getChildren(declaration->second)) {
            if (isa<semantic::SVEnumValueSymbolOp>(child))
              enumerators.emplace_back(child->getAttr("constant_value"),
                                       getSemanticLocation(child));
          }
        }
        for (auto [attribute, valueLocation] : enumerators) {
          auto spelling = dyn_cast_or_null<StringAttr>(attribute);
          FailureOr<ParsedConstant> parsed =
              spelling
                  ? parseSVInteger(spelling.getValue(), *width, valueLocation)
                  : FailureOr<ParsedConstant>(failure());
          if (failed(parsed) || !parsed->unknown.isZero()) {
            emitError(valueLocation)
                << "random enum values must be fixed two-state constants";
            return failure();
          }
          APInt bits = parsed->value;
          if (!llvm::is_contained(values, bits))
            values.push_back(bits);
        }
        if (values.empty()) {
          emitError(location) << "random enum domain has no values";
          return failure();
        }
        llvm::sort(values,
                   [](const APInt &a, const APInt &b) { return a.ult(b); });
        found = enumValues.try_emplace(enumeration, std::move(values)).first;
      }
      SmallVector<RandomDomainPattern> patterns;
      APInt mask = widthMask(*width);
      for (const APInt &value : found->second)
        patterns.push_back({mask, value});
      return patterns;
    }
    auto combine = [&](SmallVector<RandomDomainPattern> &result,
                       ArrayRef<RandomDomainPattern> nested,
                       uint64_t offset) -> LogicalResult {
      if (nested.size() != 0 &&
          result.size() > maxRandomDomainPatterns / nested.size()) {
        emitError(location) << "random finite-domain expansion exceeds "
                            << maxRandomDomainPatterns << " patterns";
        return failure();
      }
      SmallVector<RandomDomainPattern> combined;
      combined.reserve(result.size() * nested.size());
      for (const RandomDomainPattern &outer : result)
        for (const RandomDomainPattern &inner : nested)
          combined.push_back(
              {outer.mask | (inner.mask.zextOrTrunc(*width).shl(offset)),
               outer.value | (inner.value.zextOrTrunc(*width).shl(offset))});
      result = std::move(combined);
      return success();
    };
    auto arrayDomain =
        [&](Type elementType,
            uint64_t count) -> FailureOr<SmallVector<RandomDomainPattern>> {
      std::optional<uint64_t> elementWidth =
          getSemanticBitstreamWidth(elementType);
      FailureOr<SmallVector<RandomDomainPattern>> element =
          buildWholeDomain(elementType, location);
      if (!elementWidth || *elementWidth == 0 || failed(element))
        return failure();
      SmallVector<RandomDomainPattern> result{
          {APInt(*width, 0), APInt(*width, 0)}};
      for (uint64_t index = 0; index != count; ++index)
        if (failed(combine(result, *element, index * *elementWidth)))
          return failure();
      return result;
    };
    if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
      std::optional<uint64_t> elementWidth =
          getSemanticBitstreamWidth(array.getElementType());
      if (!elementWidth || *elementWidth == 0 || *width % *elementWidth != 0)
        return failure();
      return arrayDomain(array.getElementType(), *width / *elementWidth);
    }
    if (auto array = dyn_cast<semantic::PackedArrayType>(type))
      return arrayDomain(array.getElementType(), array.getSize());
    if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
      if (!aggregate.getIsPacked())
        return failure();
      // IEEE 1800-2023 18.4 treats packed structs and untagged unions as
      // integral variables. In particular, an enum member does not restrict
      // their random domain to its enumerators. Only a standalone enum (or
      // an array of enums) has that finite semantic domain.
      if (!aggregate.getIsTagged())
        return SmallVector<RandomDomainPattern>{
            {APInt(*width, 0), APInt(*width, 0)}};
      if (aggregate.getIsUnion()) {
        uint64_t tagBits = aggregate.getTagBits();
        if (tagBits == 0 || tagBits > *width)
          return failure();
        uint64_t payloadWidth = *width - tagBits;
        SmallVector<RandomDomainPattern> result;
        for (Attribute fieldAttr : aggregate.getFields()) {
          auto field = dyn_cast<DictionaryAttr>(fieldAttr);
          auto typeAttr = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
          auto ordinal =
              field ? field.getAs<IntegerAttr>("ordinal") : IntegerAttr{};
          if (!typeAttr || !ordinal || ordinal.getValue().isNegative() ||
              ordinal.getValue().getActiveBits() > 64)
            return failure();
          uint64_t fieldOrdinal = ordinal.getValue().getZExtValue();
          if (APInt(64, fieldOrdinal).getActiveBits() > tagBits)
            return failure();
          Type fieldType = typeAttr.getValue();
          uint64_t fieldWidth = 0;
          SmallVector<RandomDomainPattern> fieldPatterns{
              {APInt(*width, 0), APInt(*width, 0)}};
          if (!isa<semantic::VoidType>(fieldType)) {
            std::optional<uint64_t> packedWidth =
                getSemanticBitstreamWidth(fieldType);
            FailureOr<SmallVector<RandomDomainPattern>> nested =
                buildWholeDomain(fieldType, location);
            if (!packedWidth || *packedWidth > payloadWidth || failed(nested))
              return failure();
            fieldWidth = *packedWidth;
            fieldPatterns = std::move(*nested);
          }
          APInt paddingMask = widthMask(payloadWidth).zextOrTrunc(*width) &
                              ~widthMask(fieldWidth).zextOrTrunc(*width);
          APInt tagMask =
              widthMask(tagBits).zextOrTrunc(*width).shl(payloadWidth);
          APInt tagValue = APInt(*width, fieldOrdinal).shl(payloadWidth);
          for (const RandomDomainPattern &pattern : fieldPatterns) {
            result.push_back(
                {pattern.mask.zextOrTrunc(*width) | paddingMask | tagMask,
                 pattern.value.zextOrTrunc(*width) | tagValue});
            if (result.size() > maxRandomDomainPatterns) {
              emitError(location) << "random finite-domain expansion exceeds "
                                  << maxRandomDomainPatterns << " patterns";
              return failure();
            }
          }
        }
        return result;
      }
      return SmallVector<RandomDomainPattern>{
          {APInt(*width, 0), APInt(*width, 0)}};
    }
    return SmallVector<RandomDomainPattern>{
        {APInt(*width, 0), APInt(*width, 0)}};
  };

  std::function<LogicalResult(Type, uint64_t,
                              SmallVectorImpl<RandomSubdomain> &, Location)>
      collectRandomSubdomains;
  collectRandomSubdomains = [&](Type type, uint64_t baseOffset,
                                SmallVectorImpl<RandomSubdomain> &result,
                                Location location) -> LogicalResult {
    std::optional<uint64_t> width = getSemanticBitstreamWidth(type);
    if (!width || *width == 0 || *width > UINT32_MAX ||
        baseOffset > UINT32_MAX - *width)
      return failure();
    if (isa<semantic::EnumType>(type)) {
      FailureOr<SmallVector<RandomDomainPattern>> patterns =
          buildWholeDomain(type, location);
      if (failed(patterns))
        return failure();
      result.push_back({baseOffset, *width, std::move(*patterns)});
      return success();
    }
    if (isa<semantic::RangedPackedArrayType, semantic::RangedUnpackedArrayType>(
            type)) {
      Type elementType =
          isa<semantic::RangedPackedArrayType>(type)
              ? cast<semantic::RangedPackedArrayType>(type).getElementType()
              : cast<semantic::RangedUnpackedArrayType>(type).getElementType();
      std::optional<uint64_t> elementWidth =
          getSemanticBitstreamWidth(elementType);
      if (!elementWidth || *elementWidth == 0 || *width % *elementWidth != 0)
        return failure();
      for (uint64_t index = 0; index != *width / *elementWidth; ++index)
        if (failed(collectRandomSubdomains(elementType,
                                           baseOffset + index * *elementWidth,
                                           result, location)))
          return failure();
      return success();
    }
    if (isa<semantic::PackedArrayType, semantic::UnpackedArrayType>(type)) {
      Type elementType =
          isa<semantic::PackedArrayType>(type)
              ? cast<semantic::PackedArrayType>(type).getElementType()
              : cast<semantic::UnpackedArrayType>(type).getElementType();
      uint64_t count = isa<semantic::PackedArrayType>(type)
                           ? cast<semantic::PackedArrayType>(type).getSize()
                           : cast<semantic::UnpackedArrayType>(type).getSize();
      std::optional<uint64_t> elementWidth =
          getSemanticBitstreamWidth(elementType);
      if (!elementWidth || *elementWidth == 0)
        return failure();
      for (uint64_t index = 0; index != count; ++index)
        if (failed(collectRandomSubdomains(elementType,
                                           baseOffset + index * *elementWidth,
                                           result, location)))
          return failure();
      return success();
    }
    if (auto aggregate = dyn_cast<semantic::SourceAggregateType>(type)) {
      if (!aggregate.getIsPacked())
        return failure();
      if (aggregate.getIsUnion() && aggregate.getIsTagged()) {
        FailureOr<SmallVector<RandomDomainPattern>> patterns =
            buildWholeDomain(type, location);
        if (failed(patterns))
          return failure();
        result.push_back({baseOffset, *width, std::move(*patterns)});
        return success();
      }
      // A packed aggregate's full bit representation is a legal rand/randc
      // value, including unnamed encodings of any nested enum members.
      return success();
    }
    return success();
  };

  // Freeze object randomization into each call before its semantic class and
  // constraint declarations are erased. The unit-lowering pass is isolated,
  // so the cloned constraint expressions and this compact field inventory are
  // its complete compiler-owned randomization plan.
  llvm::DenseMap<Operation *, bool> randomizationBehaviorCache;
  auto hasObservableRandomizationBehavior =
      [&](semantic::SVClassTypeOp classType) -> FailureOr<bool> {
    auto cached = randomizationBehaviorCache.find(classType);
    if (cached != randomizationBehaviorCache.end())
      return cached->second;
    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(classType, hierarchy,
                                     "randomization behavior analysis")))
      return failure();
    for (semantic::SVClassTypeOp hierarchyClass : hierarchy)
      for (Operation *member : getChildren(hierarchyClass)) {
        if (auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
            property && property.getRandMode() != semantic::SVRandMode::None) {
          randomizationBehaviorCache[classType] = true;
          return true;
        }
        if (auto method = getClassMethod(member);
            method && method.getIsPrePostRandomize().value_or(false) &&
            !method.getIsBuiltin().value_or(false)) {
          randomizationBehaviorCache[classType] = true;
          return true;
        }
      }
    SmallVector<EffectiveConstraintGroup> effectiveConstraints;
    collectEffectiveConstraints(hierarchy, effectiveConstraints);
    bool hasBehavior = !effectiveConstraints.empty();
    randomizationBehaviorCache[classType] = hasBehavior;
    return hasBehavior;
  };

  auto getBoundedRandomSize =
      [&](ArrayRef<Operation *> activeRoots,
          llvm::function_ref<bool(Operation *)> isSizeOperand,
          llvm::function_ref<std::optional<StringRef>(Operation *)>
              referencedConstant) -> std::optional<APSInt> {
    auto evaluateConstant = [&](Operation *expression) {
      return evaluateRandomConstantOperand(expression, referencedConstant);
    };
    // Refine named integral leaves with always-active constant bounds, then
    // propagate their intervals through typed header arithmetic. Every
    // intermediate must preserve its mathematical interval; possible wrap
    // uses the whole result type instead of an unsound small shadow.
    auto variableBounds =
        [&](Operation *reference) -> std::optional<RandomIntegralBounds> {
      auto variable =
          reference->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto type = reference->getAttrOfType<TypeAttr>("semantic_type");
      std::optional<uint64_t> width =
          type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
      if (!variable || !width || *width == 0 || *width > 64)
        return std::nullopt;
      bool isSigned = isSignedSemanticType(type.getValue());
      RandomIntegralBounds bounds{
          APSInt(isSigned ? APInt::getSignedMinValue(*width).sext(
                                randomConstantWidth)
                          : APInt(randomConstantWidth, 0),
                 false),
          APSInt(
              isSigned
                  ? APInt::getSignedMaxValue(*width).sext(randomConstantWidth)
                  : APInt::getMaxValue(*width).zext(randomConstantWidth),
              false)};
      auto isVariable = [&](Operation *candidate) {
        candidate = peelValuePreservingConversions(candidate);
        auto referenced =
            isa<semantic::SVNamedValueExpressionOp>(candidate)
                ? candidate->getAttrOfType<SymbolRefAttr>("referenced_symbol")
                : SymbolRefAttr{};
        return referenced &&
               referenced.getLeafReference() == variable.getLeafReference();
      };
      for (Operation *root : activeRoots) {
        if (auto upper =
                getRandomUpperBound(root, isVariable, evaluateConstant);
            upper && *upper < bounds.upper)
          bounds.upper = *upper;
        if (auto lower =
                getRandomLowerBound(root, isVariable, evaluateConstant);
            lower && *lower > bounds.lower)
          bounds.lower = *lower;
      }
      return bounds.lower <= bounds.upper
                 ? std::optional<RandomIntegralBounds>(bounds)
                 : std::nullopt;
    };
    auto upperBound = [&](Operation *operand) -> std::optional<APSInt> {
      auto bounds = evaluateRandomOperandBounds(operand, variableBounds,
                                                referencedConstant);
      return bounds ? std::optional<APSInt>(bounds->upper) : std::nullopt;
    };
    std::optional<APSInt> bound;
    for (Operation *root : activeRoots)
      if (std::optional<APSInt> rootBound =
              getRandomUpperBound(root, isSizeOperand, upperBound);
          rootBound && (!bound || *rootBound < *bound))
        bound = rootBound;
    return bound;
  };

  auto freezeScopeRandomizeContract =
      [&](semantic::SVCallExpressionOp call,
          SmallVector<Operation *> callChildren) -> bool {
    Location location = getSemanticLocation(call);
    uint64_t argumentCount = call.getArgumentCount();
    if (argumentCount > callChildren.size()) {
      emitError(location) << "std::randomize has malformed argument metadata";
      invalid = true;
      return true;
    }
    size_t argumentStart = callChildren.size() - argumentCount;
    ArrayRef<Operation *> argumentNodes =
        ArrayRef(callChildren).drop_front(argumentStart);
    SmallVector<Operation *> constraintRoots(
        callChildren.begin(), callChildren.begin() + argumentStart);
    if (failed(
            expandStaticRandomForeachConstraints(constraintRoots, builder)) ||
        failed(expandStaticRandomArrayReductions(constraintRoots, builder)) ||
        failed(expandStaticRandomUniquenessConstraints(constraintRoots,
                                                       builder))) {
      invalid = true;
      return true;
    }

    struct ScopeProperty {
      FlatSymbolRefAttr field;
      StringAttr path;
      SymbolRefAttr symbol;
      Type type;
      uint64_t width;
      bool isSigned;
      SmallVector<RandomSubdomain> domains;
      sim::RandomContainerSizeAttr containerSize;
      sim::RandomContainerElementsAttr containerElements;
    };
    SmallVector<ScopeProperty> properties;
    llvm::DenseMap<Operation *, RandomContainerShadow> containerShadows;
    llvm::DenseMap<unsigned, unsigned> containerElementIndices;
    llvm::DenseSet<SymbolRefAttr> shadowedContainers;
    auto referencedConstant =
        [&](Operation *value) -> std::optional<StringRef> {
      auto reference = value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (symbol == semanticSymbols.end() ||
          !isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
               semantic::SVSpecparamSymbolOp>(symbol->second))
        return std::nullopt;
      auto constant =
          symbol->second->getAttrOfType<StringAttr>("constant_value");
      return constant ? std::optional<StringRef>(constant.getValue())
                      : std::nullopt;
    };
    auto evaluateConstant = [&](Operation *expression) {
      return evaluateRandomConstantOperand(expression, referencedConstant);
    };
    llvm::DenseMap<Operation *, unsigned> randomIndices;
    uint64_t totalWidth = 0;
    for (Operation *argument : argumentNodes) {
      auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(argument);
      SmallVector<Operation *> operands =
          assignment ? getChildren(assignment) : SmallVector<Operation *>{};
      Operation *variable = operands.size() == 2 ? operands.front() : nullptr;
      if (!assignment || operands.size() != 2 ||
          !isa<semantic::SVEmptyArgumentExpressionOp>(operands.back()) ||
          !variable ||
          !isa<semantic::SVNamedValueExpressionOp,
               semantic::SVHierarchicalValueExpressionOp>(variable)) {
        emitError(getSemanticLocation(argument))
            << "std::randomize arguments must be variable identifiers";
        invalid = true;
        return true;
      }
      auto reference =
          variable->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto path = variable->getAttrOfType<StringAttr>("referenced_path");
      auto semanticTypeAttr =
          variable->getAttrOfType<TypeAttr>("semantic_type");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (!reference || !path || !semanticTypeAttr ||
          symbol == semanticSymbols.end()) {
        emitError(getSemanticLocation(variable))
            << "std::randomize variable does not resolve in its call scope";
        invalid = true;
        return true;
      }
      if (randomIndices.contains(symbol->second)) {
        emitError(getSemanticLocation(variable))
            << "std::randomize lists the same variable more than once";
        invalid = true;
        return true;
      }
      // A class instance property is a variable in the method's scope
      // (8.11 and 18.12, lrm-2023.txt:11705–11709,36569–36582).
      FlatSymbolRefAttr field;
      if (auto property =
              dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
          property &&
          property.getLifetime() != semantic::SVVariableLifetime::Static) {
        field = classFieldSymbols.lookup(property);
        if (!field) {
          emitError(getSemanticLocation(variable))
              << "std::randomize instance property has no class field";
          invalid = true;
          return true;
        }
      }
      FailureOr<Type> type = getNormalizedSemanticType(variable);
      if (succeeded(type) &&
          isa<sim::DynamicArrayType, sim::QueueType>(*type)) {
        // Scope variables follow the class rules for sizing and writing their
        // elements (18.4 and 18.12, lrm-2023.txt:34401–34405,36575–36582).
        auto isSizeCall = [&](Operation *expression) {
          auto method =
              dyn_cast_or_null<semantic::SVCallExpressionOp>(expression);
          if (!method || !method.getIsSystemCall() ||
              method.getCalleeName() != "size")
            return false;
          auto inputs = getChildren(method);
          return inputs.size() == 1 &&
                 inputs.front()->getAttrOfType<SymbolRefAttr>(
                     "referenced_symbol") == reference;
        };
        SmallVector<Operation *> elementReferences;
        Operation *sizeCall = nullptr;
        for (Operation *root : constraintRoots)
          root->walk([&](semantic::SVNamedValueExpressionOp name) {
            if (name->getAttrOfType<SymbolRefAttr>("referenced_symbol") !=
                reference)
              return;
            Operation *parent = name->getParentOp();
            if (isSizeCall(parent)) {
              if (!sizeCall)
                sizeCall = parent;
              return;
            }
            auto method = dyn_cast<semantic::SVCallExpressionOp>(parent);
            bool reduction =
                method && method.getIsSystemCall() &&
                isRandomArrayReductionMethod(method.getCalleeName()) &&
                getChildren(parent).back() == name.getOperation();
            if (!reduction &&
                !isa<semantic::SVUniquenessConstraintOp>(parent) &&
                (!isa<semantic::SVElementSelectExpressionOp,
                      semantic::SVForeachConstraintOp>(parent) ||
                 getChildren(parent).front() != name.getOperation())) {
              emitError(getSemanticLocation(name))
                  << "std::randomize dynamic containers require size(), "
                     "element "
                     "selects, foreach, reductions, or unique in constraints";
              invalid = true;
              return;
            }
            elementReferences.push_back(name);
          });
        if (invalid)
          return true;
        auto isSizeOperand = [&](Operation *operand) {
          return isSizeCall(
              peelValuePreservingConversions(operand, /*nonnegative=*/true));
        };
        auto bound = getBoundedRandomSize(constraintRoots, isSizeOperand,
                                          referencedConstant);
        if (!bound || !sizeCall || *bound > maxRandomContainerShadowElements) {
          emitError(getSemanticLocation(variable))
              << "std::randomize dynamic containers require a hard size() "
                 "bound "
                 "within the executable shadow limit";
          invalid = true;
          return true;
        }
        uint64_t count =
            bound->isStrictlyPositive() ? bound->getZExtValue() : 1;
        Type element =
            TypeSwitch<Type, Type>(semanticTypeAttr.getValue())
                .Case<semantic::DynArrayType, semantic::QueueType>(
                    [](auto array) { return array.getElementType(); })
                .Default(Type{});
        if (!element) {
          emitError(getSemanticLocation(variable))
              << "std::randomize dynamic container has no semantic element "
                 "type";
          invalid = true;
          return true;
        }
        auto shadow = semantic::RangedUnpackedArrayType::get(
            context, element, 0, static_cast<int64_t>(count) - 1);
        auto shadowType = normalizeSemanticType(shadow, location, call);
        auto shadowWidth = succeeded(shadowType)
                               ? getRandomPropertyWidth(*shadowType)
                               : std::nullopt;
        SmallVector<RandomSubdomain> domains;
        unsigned sizeWidth = builder.getI32Type().getWidth();
        if (!shadowWidth ||
            sizeWidth + uint64_t(*shadowWidth) > UINT32_MAX - totalWidth ||
            failed(collectRandomSubdomains(shadow, 0, domains, location))) {
          emitError(getSemanticLocation(variable))
              << "std::randomize dynamic container has no executable element "
                 "domain";
          invalid = true;
          return true;
        }
        unsigned sizeIndex = properties.size();
        randomIndices[symbol->second] = sizeIndex;
        containerElementIndices[sizeIndex] = sizeIndex + 1;
        RandomSubdomain nonnegative;
        nonnegative.offset = sizeWidth - 1;
        nonnegative.width = 1;
        nonnegative.patterns.push_back({APInt(1, 1), APInt(1, 0)});
        properties.push_back(
            {field,
             path,
             reference,
             builder.getI32Type(),
             sizeWidth,
             /*isSigned=*/true,
             {std::move(nonnegative)},
             sim::RandomContainerSizeAttr::get(context, *type, 0, true),
             {}});
        properties.push_back(
            {field,
             path,
             reference,
             *shadowType,
             *shadowWidth,
             isSignedSemanticType(shadow),
             std::move(domains),
             {},
             sim::RandomContainerElementsAttr::get(context, *type, sizeIndex)});
        totalWidth += sizeWidth + uint64_t(*shadowWidth);
        for (Operation *referenceNode : elementReferences) {
          referenceNode->setAttr("semantic_type", TypeAttr::get(shadow));
          containerShadows[referenceNode] = {count, sizeCall};
        }
        shadowedContainers.insert(reference);
        continue;
      }
      std::optional<unsigned> width =
          succeeded(type) ? getRandomPropertyWidth(*type) : std::nullopt;
      if (failed(type) || !width || *width == 0) {
        emitError(getSemanticLocation(variable))
            << "std::randomize variables must have fixed integral bitstreams "
               "or IEEE real types";
        invalid = true;
        return true;
      }
      if (*width > UINT32_MAX - totalWidth) {
        emitError(location)
            << "the executable std::randomize plan exceeds its 32-bit bit "
               "offset space";
        invalid = true;
        return true;
      }
      SmallVector<RandomSubdomain> domains;
      if (failed(collectRandomSubdomains(semanticTypeAttr.getValue(), 0,
                                         domains,
                                         getSemanticLocation(variable)))) {
        emitError(getSemanticLocation(variable))
            << "std::randomize variable has an unsupported semantic domain";
        invalid = true;
        return true;
      }
      unsigned index = properties.size();
      randomIndices[symbol->second] = index;
      properties.push_back(
          ScopeProperty{field,
                        path,
                        reference,
                        *type,
                        *width,
                        isSignedSemanticType(semanticTypeAttr.getValue()),
                        std::move(domains),
                        {},
                        {}});
      totalWidth += *width;
    }
    if (properties.size() > 64) {
      emitError(location)
          << "the executable std::randomize property boundary is 64";
      invalid = true;
      return true;
    }

    if (!containerShadows.empty()) {
      if (failed(expandShadowedRandomArrayReductions(
              constraintRoots, containerShadows, builder))) {
        invalid = true;
        return true;
      }
      for (Operation *&root : constraintRoots)
        if (failed(guardRandomContainerElements(root, containerShadows,
                                                builder))) {
          invalid = true;
          return true;
        }
      if (failed(
              expandStaticRandomForeachConstraints(constraintRoots, builder)) ||
          failed(expandStaticRandomArrayReductions(constraintRoots, builder)) ||
          failed(expandStaticRandomUniquenessConstraints(constraintRoots,
                                                         builder))) {
        invalid = true;
        return true;
      }
      replaceInvalidRandomContainerReads(
          constraintRoots,
          [&](Operation *value) {
            auto reference =
                value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
            auto type = value->getAttrOfType<TypeAttr>("semantic_type");
            return reference && type &&
                   isa<semantic::RangedUnpackedArrayType>(type.getValue()) &&
                   shadowedContainers.contains(reference);
          },
          evaluateConstant, builder);
    }

    SmallVector<uint64_t> propertyWidths, propertyOffsets;
    uint64_t propertyOffset = 0;
    for (const ScopeProperty &property : properties) {
      propertyWidths.push_back(property.width);
      propertyOffsets.push_back(propertyOffset);
      propertyOffset += property.width;
    }
    auto propertyForExpression =
        [&](Operation *expression) -> std::optional<unsigned> {
      auto reference =
          expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (symbol == semanticSymbols.end())
        return std::nullopt;
      auto found = randomIndices.find(symbol->second);
      if (found == randomIndices.end())
        return std::nullopt;
      auto elements = containerElementIndices.find(found->second);
      auto parent = dyn_cast_or_null<semantic::SVCallExpressionOp>(
          expression->getParentOp());
      if (elements != containerElementIndices.end() &&
          !(parent && parent.getIsSystemCall() &&
            parent.getCalleeName() == "size"))
        return elements->second;
      return found->second;
    };
    auto getPath = [&](Operation *expression) {
      return getRandomConstraintPath(expression, propertyWidths,
                                     propertyForExpression);
    };
    bool hasPriorityCalls = false;
    for (Operation *root : constraintRoots)
      root->walk([&](semantic::SVCallExpressionOp call) {
        hasPriorityCalls |= !call.getIsSystemCall();
      });
    for (Operation *root : constraintRoots)
      if (failed(freezeRandomConstraintPriorityInputs(
              root, propertyOffsets, totalWidth, builder, getPath,
              [&](Type type, unsigned ordinal) {
                return getRandomStructureField(type, ordinal);
              },
              hasPriorityCalls))) {
        invalid = true;
        return true;
      }
    auto resolveScopeFunction = [&](semantic::SVCallExpressionOp function)
        -> FailureOr<RandomConstraintCallTarget> {
      auto reference =
          function->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      auto target =
          symbol == semanticSymbols.end()
              ? semantic::SVSubroutineSymbolOp{}
              : dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second);
      if (function.getIsSystemCall() || !target ||
          target.getSubroutineKind() != semantic::SVSubroutineKind::Function ||
          target.getIsConstructor().value_or(false) ||
          target.getIsBuiltin().value_or(false) ||
          target.getIsDpiImport().value_or(false)) {
        emitError(getSemanticLocation(function))
            << "scope constraints require a user-defined SystemVerilog "
               "function";
        return failure();
      }
      bool instanceMethod =
          getOwningClass(target) && !target.getIsStatic().value_or(false);
      auto operands = getChildren(function);
      if (instanceMethod && function.getHasThisClass() &&
          operands.size() == function.getArgumentCount() + 1)
        return resolveConstraintHelperReceiver(function, target, operands[0]);
      if (instanceMethod || function.getHasThisClass() ||
          operands.size() != function.getArgumentCount()) {
        emitError(getSemanticLocation(function))
            << "scope constraint instance functions require a frozen receiver "
               "plan";
        return failure();
      }
      return RandomConstraintCallTarget{target, {}};
    };
    auto isScopeArrayFunction = [&](semantic::SVCallExpressionOp expression) {
      if (!expression.getIsSystemCall())
        return false;
      StringRef name = expression.getCalleeName();
      if (name == "size") {
        auto operands = getChildren(expression);
        auto property = operands.size() == 1
                            ? propertyForExpression(operands.front())
                            : std::nullopt;
        return property && properties[*property].containerSize;
      }
      return isRandomArrayReductionMethod(name) || name == "index";
    };
    if (failed(expandRandomConstraintFunctions(
            constraintRoots, semanticSymbols, builder, randomIndices,
            [&](semantic::SVCallExpressionOp expression) {
              return isScopeArrayFunction(expression) ||
                     (expression.getIsSystemCall() &&
                      isRandomConstraintSystemFunction(
                          expression.getCalleeName()));
            },
            resolveScopeFunction))) {
      invalid = true;
      return true;
    }

    for (Operation *root : constraintRoots) {
      if (!isa<semantic::SVConstraintListOp>(root)) {
        emitError(getSemanticLocation(root))
            << "std::randomize has malformed inline constraint metadata";
        invalid = true;
        return true;
      }
      root->walk([&](Operation *nested) {
        auto function = dyn_cast<semantic::SVCallExpressionOp>(nested);
        if (function && isScopeArrayFunction(function))
          return;
        if (function &&
            !sim::has<sim::metadata::RandomNativeFunction>(function) &&
            !(function.getIsSystemCall() &&
              isRandomConstraintSystemFunction(function.getCalleeName()))) {
          emitError(getSemanticLocation(nested))
              << "unsupported system function in std::randomize constraint";
          invalid = true;
          return;
        }
        if (isa<semantic::SVExpressionConstraintOp>(nested))
          return;
        if (auto solve =
                dyn_cast<semantic::SVSolveBeforeConstraintOp>(nested)) {
          auto solveCount = solve->getAttrOfType<IntegerAttr>("solve_count");
          auto afterCount = solve->getAttrOfType<IntegerAttr>("after_count");
          SmallVector<Operation *> operands = getChildren(solve);
          if (!solveCount || !afterCount ||
              solveCount.getValue().isNegative() ||
              afterCount.getValue().isNegative() ||
              solveCount.getValue().getActiveBits() > 64 ||
              afterCount.getValue().getActiveBits() > 64 ||
              solveCount.getValue().getZExtValue() > operands.size() ||
              afterCount.getValue().getZExtValue() !=
                  operands.size() - solveCount.getValue().getZExtValue()) {
            emitError(getSemanticLocation(solve))
                << "std::randomize solve-before metadata is malformed";
            invalid = true;
            return;
          }
          return;
        }
        if (isa<semantic::SVConstraintListOp,
                semantic::SVImplicationConstraintOp,
                semantic::SVConditionalConstraintOp,
                semantic::SVUniquenessConstraintOp,
                semantic::SVDisableSoftConstraintOp,
                semantic::SVForeachConstraintOp>(nested))
          return;
        if (nested->hasTrait<OpTrait::SemanticDeclarativeNode>() &&
            !isa<semantic::SVExpressionConstraintOp>(nested)) {
          emitError(getSemanticLocation(nested))
              << "constraint form is outside the executable hard-expression "
                 "boundary: "
              << nested->getName();
          invalid = true;
          return;
        }
        if (nested->hasTrait<OpTrait::SemanticASTNode>() &&
            !isSupportedRandomConstraintExpression(nested)) {
          emitError(getSemanticLocation(nested))
              << "constraint expression is outside the total side-effect-free "
                 "executable boundary: "
              << nested->getName();
          invalid = true;
        }
      });
    }
    if (invalid)
      return true;

    for (Operation *root : constraintRoots) {
      root->walk([&](Operation *nested) {
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        if (!reference)
          return;
        auto symbol = semanticSymbols.find(reference.getLeafReference());
        if (symbol == semanticSymbols.end())
          return;
        auto random = propertyForExpression(nested);
        if (random && !sim::has<sim::metadata::RandomFunctionState>(nested)) {
          // Bind the scalar size() result. The receiver keeps its container
          // type.
          Operation *target = properties[*random].containerSize
                                  ? nested->getParentOp()
                                  : nested;
          sim::set<sim::metadata::RandomVariable>(
              target, builder.getI32IntegerAttr(*random));
          return;
        }
        if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
                semantic::SVSpecparamSymbolOp>(symbol->second))
          copyConstantSymbolValue(nested, symbol->second);
      });
      root->walk([&](Operation *nested) {
        if (!isa<semantic::SVMemberAccessExpressionOp,
                 semantic::SVElementSelectExpressionOp,
                 semantic::SVRangeSelectExpressionOp>(nested))
          return;
        auto path = getPath(nested);
        if (failed(path)) {
          invalid = true;
          return;
        }
        if (*path && (**path).precise && !(**path).isState)
          sim::set<sim::metadata::RandomVariableBitOffset>(
              nested,
              builder.getI64IntegerAttr(propertyOffsets[(**path).property] +
                                        (**path).offset));
      });
    }

    SmallVector<Attribute> propertyAttrs;
    propertyAttrs.reserve(properties.size());
    for (auto [index, property] : llvm::enumerate(properties))
      propertyAttrs.push_back(sim::RandomPropertyAttr::get(
          context, property.field,
          property.field ? StringAttr{} : property.path,
          property.field ? SymbolRefAttr{} : property.symbol, property.type,
          property.width, index, property.isSigned, /*isRandC=*/false,
          /*modeStorage=*/std::nullopt, property.containerSize, /*nested=*/{},
          /*member=*/{}, /*elementModeField=*/{},
          /*elementModeStorage=*/std::nullopt, /*elementWidth=*/std::nullopt,
          /*cycle=*/{}, randomDomains(property.domains),
          property.containerElements));

    sim::mark<sim::metadata::Randomize>(call);
    sim::mark<sim::metadata::RandomizeScope>(call);
    sim::mark<sim::metadata::RandomizeExplicitProperties>(call);
    if (properties.empty())
      sim::mark<sim::metadata::RandomizeCheckerOnly>(call);
    sim::set<sim::metadata::RandomProperties>(
        call, builder.getArrayAttr(propertyAttrs));
    sim::set<sim::metadata::RandomContainerProperties>(
        call, builder.getArrayAttr({}));
    sim::set<sim::metadata::RandomNestedConstraintModes>(
        call, builder.getArrayAttr({}));
    sim::set<sim::metadata::RandomNestedHooks>(call, builder.getArrayAttr({}));
    sim::set<sim::metadata::RandomRecursiveAliasGuards>(
        call, builder.getArrayAttr({}));
    sim::set<sim::metadata::RandomTotalWidth>(
        call, builder.getI64IntegerAttr(totalWidth));
    sim::set<sim::metadata::RandomConstraintCount>(
        call, builder.getI32IntegerAttr(0));
    sim::set<sim::metadata::ConstraintModeStaticStorages>(
        call, builder.getDenseI64ArrayAttr({}));

    for (Operation *argument : argumentNodes)
      argument->erase();
    call->setAttr("argument_count", builder.getI64IntegerAttr(0));
    call->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({}));
    return true;
  };

  auto createEnclosingThis =
      [&](semantic::SVCallExpressionOp call) -> Operation * {
    auto method = call->getParentOfType<semantic::SVSubroutineSymbolOp>();
    std::optional<SymbolRefAttr> reference =
        method ? method.getThisVariableSymbol() : std::nullopt;
    auto symbol = reference
                      ? semanticSymbols.find(reference->getLeafReference())
                      : semanticSymbols.end();
    if (symbol == semanticSymbols.end()) {
      // A static method has no implicit this (8.10, lrm-2023.txt:11661–11681).
      auto diagnostic = emitError(getSemanticLocation(call));
      diagnostic << call.getCalleeName() << "() ";
      if (method && method.getIsStatic().value_or(false))
        diagnostic << "has no implicit this in a static class method";
      else
        diagnostic << "without a receiver requires an enclosing class method";
      invalid = true;
      return nullptr;
    }
    OperationState state(
        call.getLoc(), semantic::SVNamedValueExpressionOp::getOperationName());
    for (StringRef name :
         {"node_id", "original_source_range", "source_range", "source_file",
          "source_end_line", "source_end_column"})
      if (Attribute value = call->getAttr(name))
        state.addAttribute(name, value);
    state.addAttribute("is_signed", builder.getBoolAttr(false));
    state.addAttribute("referenced_symbol", *reference);
    if (Attribute path = symbol->second->getAttr("hierarchical_name"))
      state.addAttribute("referenced_path", path);
    state.addAttribute("semantic_type",
                       symbol->second->getAttr("semantic_type"));
    state.addRegion()->push_back(new Block());
    return Operation::create(state);
  };

  std::function<bool(semantic::SVCallExpressionOp)> freezeRandomizeContract;
  freezeRandomizeContract = [&](semantic::SVCallExpressionOp call) -> bool {
    if (!call.getIsSystemCall() || call.getCalleeName() != "randomize")
      return false;
    if (sim::has<sim::metadata::Randomize>(call) ||
        sim::has<sim::metadata::RandomizeDispatch>(call) ||
        sim::has<sim::metadata::RandomizeNestedDispatch>(call))
      return true;
    SmallVector<Operation *> callChildren = getChildren(call);
    uint64_t argumentCount = call.getArgumentCount();
    bool hasInlineConstraints = call.getHasInlineConstraints();
    if (argumentCount == 0 && call->hasAttr("talos.implicit_this_randomize")) {
      // randomize() inside a class method is this.randomize(). Make the
      // receiver explicit, as slang does for a written `this`.
      Operation *receiver = createEnclosingThis(call);
      if (!receiver)
        return true;
      call->getRegion(0).front().push_back(receiver);
      call->removeAttr("talos.implicit_this_randomize");
      call->setAttr("argument_count", builder.getI64IntegerAttr(1));
      call->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({0}));
      callChildren = getChildren(call);
      argumentCount = 1;
    }
    if (argumentCount == 0)
      return freezeScopeRandomizeContract(call, std::move(callChildren));
    if (argumentCount > callChildren.size()) {
      emitError(getSemanticLocation(call))
          << "randomize call has malformed argument metadata";
      invalid = true;
      return true;
    }
    unsigned receiverIndex =
        static_cast<unsigned>(callChildren.size() - argumentCount);
    // Slang represents every std::randomize variable argument as an
    // assignment-expression wrapper, whereas an object method call starts
    // with the synthesized class-handle receiver. Check the syntax shape
    // before the semantic type so std::randomize(class_handle_variable) is
    // never mistaken for class_handle_variable.randomize().
    if (isa<semantic::SVAssignmentExpressionOp>(callChildren[receiverIndex]))
      return freezeScopeRandomizeContract(call, std::move(callChildren));
    bool frozenChecker = sim::has<sim::metadata::RandomizeCheckerOnly>(call);
    bool checkerOnly =
        frozenChecker || (argumentCount == 2 &&
                          isa<semantic::SVNullLiteralOp>(callChildren.back()));
    bool explicitPropertyList = argumentCount > 1 && !checkerOnly;
    llvm::SmallPtrSet<Operation *, 8> explicitProperties;
    SmallVector<Operation *> explicitPropertyArguments;
    SmallVector<semantic::SVClassPropertySymbolOp> explicitPropertySymbols;
    auto receiverTypeAttr =
        callChildren[receiverIndex]->getAttrOfType<TypeAttr>("semantic_type");
    auto receiverType =
        receiverTypeAttr
            ? dyn_cast<semantic::ClassHandleType>(receiverTypeAttr.getValue())
            : semantic::ClassHandleType{};
    if (!receiverType) {
      return freezeScopeRandomizeContract(call, std::move(callChildren));
    }
    if (checkerOnly)
      sim::mark<sim::metadata::RandomizeCheckerOnly>(call);
    if (explicitPropertyList) {
      for (uint64_t index = 1; index != argumentCount; ++index) {
        Operation *argument = callChildren[receiverIndex + index];
        if (!isa<semantic::SVNamedValueExpressionOp>(argument)) {
          emitError(getSemanticLocation(argument))
              << "randomize property argument must be a class property name";
          invalid = true;
          return true;
        }
        auto reference =
            argument->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto symbol = reference
                          ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
        auto property =
            symbol != semanticSymbols.end()
                ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
                : semantic::SVClassPropertySymbolOp{};
        if (!property) {
          emitError(getSemanticLocation(argument))
              << "randomize property argument does not resolve to a class "
                 "property";
          invalid = true;
          return true;
        }
        explicitProperties.insert(property);
        explicitPropertyArguments.push_back(argument);
        explicitPropertySymbols.push_back(property);
      }
      sim::mark<sim::metadata::RandomizeExplicitProperties>(call);
    }

    auto foundClass =
        semanticClasses.find(receiverType.getClassName().getLeafReference());
    if (auto plannedClass = sim::get<sim::metadata::RandomizePlanClass>(call)) {
      foundClass = semanticClasses.end();
      for (semantic::SVClassTypeOp candidate : classSources)
        if (classSymbols.lookup(candidate).getValue() ==
            plannedClass.getValue()) {
          foundClass = semanticClasses.find(
              cast<semantic::ClassHandleType>(candidate.getSemanticType())
                  .getClassName()
                  .getLeafReference());
          break;
        }
    }
    if (foundClass == semanticClasses.end()) {
      emitError(getSemanticLocation(call))
          << "randomize receiver class does not resolve";
      invalid = true;
      return true;
    }
    if (explicitPropertyList) {
      SmallVector<semantic::SVClassTypeOp> receiverHierarchy;
      if (failed(collectClassHierarchy(foundClass->second, receiverHierarchy,
                                       "randomize property selection"))) {
        invalid = true;
        return true;
      }
      llvm::SmallPtrSet<Operation *, 8> receiverClasses;
      for (semantic::SVClassTypeOp classType : receiverHierarchy)
        receiverClasses.insert(classType);
      for (auto [argument, property] : llvm::zip_equal(
               explicitPropertyArguments, explicitPropertySymbols)) {
        auto owner = property->getParentOfType<semantic::SVClassTypeOp>();
        if (!owner || !receiverClasses.contains(owner)) {
          emitError(getSemanticLocation(argument))
              << "randomize property argument does not belong to the "
                 "receiver class hierarchy";
          invalid = true;
          return true;
        }
      }
    }

    // A randomize call uses the dynamic object's complete property and
    // constraint set even though randomize itself is a builtin.
    if (!sim::has<sim::metadata::RandomizePlanClass>(call)) {
      FailureOr<SmallVector<CompatibleConcreteClass>> dynamicPlans =
          getCompatibleConcreteClasses(foundClass->second,
                                       "randomization dispatch");
      if (failed(dynamicPlans)) {
        invalid = true;
        return true;
      }
      llvm::sort(*dynamicPlans, [&](const CompatibleConcreteClass &lhs,
                                    const CompatibleConcreteClass &rhs) {
        if (lhs.depth != rhs.depth)
          return lhs.depth > rhs.depth;
        return classSymbols.lookup(lhs.classType).getValue() <
               classSymbols.lookup(rhs.classType).getValue();
      });
      {
        SmallVector<semantic::SVCallExpressionOp> alternatives;
        alternatives.reserve(dynamicPlans->size());
        // Clone every raw call before inserting any clone into the source call;
        // otherwise later clones would recursively contain earlier plans.
        for (const CompatibleConcreteClass &plan : *dynamicPlans) {
          auto alternative = cast<semantic::SVCallExpressionOp>(call->clone());
          if (checkerOnly) {
            SmallVector<Operation *> alternativeChildren =
                getChildren(alternative);
            if (!frozenChecker &&
                (alternativeChildren.empty() ||
                 !isa<semantic::SVNullLiteralOp>(alternativeChildren.back()))) {
              emitError(getSemanticLocation(call))
                  << "randomize(null) has malformed checker metadata";
              invalid = true;
              return true;
            }
            if (!frozenChecker) {
              alternativeChildren.back()->erase();
              alternative->setAttr("argument_count",
                                   builder.getI64IntegerAttr(1));
              alternative->setAttr("defaulted_arguments",
                                   builder.getDenseI64ArrayAttr({0}));
            }
          }
          sim::set<sim::metadata::RandomizePlanClass>(
              alternative,
              FlatSymbolRefAttr::get(
                  context, classSymbols.lookup(plan.classType).getValue()));
          alternatives.push_back(alternative);
        }
        OpBuilder alternativeBuilder =
            OpBuilder::atBlockEnd(&call->getRegion(0).front());
        for (semantic::SVCallExpressionOp alternative : alternatives) {
          alternativeBuilder.insert(alternative);
          freezeRandomizeContract(alternative);
        }
        sim::mark<sim::metadata::RandomizeDispatch>(call);
        sim::set<sim::metadata::RandomReceiverIndex>(
            call, builder.getI32IntegerAttr(receiverIndex));
        if (explicitPropertyList) {
          for (Operation *argument : explicitPropertyArguments)
            argument->erase();
          call->setAttr("argument_count", builder.getI64IntegerAttr(1));
          call->setAttr("defaulted_arguments",
                        builder.getDenseI64ArrayAttr({0}));
        }
        return true;
      }
    }

    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(foundClass->second, hierarchy,
                                     "randomization"))) {
      invalid = true;
      return true;
    }

    struct RandomObjectPathElement {
      FlatSymbolRefAttr field;
      Type concreteType;
      Type storageType;
      unsigned modeIndex;
    };
    struct RandomProperty {
      Operation *source;
      FlatSymbolRefAttr field;
      StringAttr referencePath;
      Type type;
      uint64_t width;
      unsigned modeIndex;
      bool isContainerSize;
      Type containerType;
      uint64_t sizeConstraintMask;
      bool hasUnconditionalSizeConstraint;
      FlatSymbolRefAttr nestedObjectField;
      Type nestedObjectType;
      Type nestedObjectStorageType;
      unsigned nestedModeIndex;
      bool isSigned;
      bool isRandC;
      FlatSymbolRefAttr randcKeyField;
      FlatSymbolRefAttr randcPositionField;
      StringAttr randcKeyPath;
      StringAttr randcPositionPath;
      IntegerAttr randomModeStorage;
      SmallVector<RandomSubdomain> domains;
      SmallVector<RandomObjectPathElement> nestedObjectPath{};
      DenseI64ArrayAttr storagePath{};
      Type storageType{};
      uint64_t parentModeMask = 0;
      sim::RandomStructMemberAttr structMember{};
      uint64_t staticModeMask = UINT64_MAX;
      /// The size property whose container's leading elements this is.
      std::optional<unsigned> containerElementsOf{};
    };
    struct ClassElementSource {
      semantic::SVClassPropertySymbolOp source;
      Type type;
      unsigned modeIndex;
    };
    struct RandomContainerProperty {
      Operation *source;
      FlatSymbolRefAttr field;
      Type type;
      Type elementType;
      unsigned elementWidth;
      unsigned modeIndex;
      FlatSymbolRefAttr nestedObjectField{};
      Type nestedObjectType{};
      Type nestedObjectStorageType{};
      unsigned nestedModeIndex{};
      SmallVector<RandomObjectPathElement> nestedObjectPath{};
      bool inertClassHandles{};
      std::optional<ClassElementSource> classElement;
    };
    struct NestedObjectPlan {
      Operation *source;
      FlatSymbolRefAttr field;
      Type concreteType;
      Type storageType;
      SmallVector<semantic::SVClassTypeOp> hierarchy;
      SmallVector<EffectiveConstraintGroup> constraintGroups;
      SmallVector<unsigned> globalConstraintIndices;
      unsigned outerModeIndex;
      semantic::SVSubroutineSymbolOp preHook;
      semantic::SVSubroutineSymbolOp postHook;
      SmallVector<RandomObjectPathElement> nestedObjectPath;
    };
    struct RecursiveAliasGuard {
      FlatSymbolRefAttr field;
      Type concreteType;
      Type storageType;
      unsigned outerModeIndex;
      SmallVector<RandomObjectPathElement> path;
      unsigned aliasDepth;
    };
    auto objectStep = [&](const RandomObjectPathElement &element) {
      return sim::RandomObjectStepAttr::get(
          context, element.field,
          cast<sim::ClassHandleType>(element.storageType),
          cast<sim::ClassHandleType>(element.concreteType), element.modeIndex);
    };
    auto nestedObject = [&](FlatSymbolRefAttr field, Type concreteType,
                            Type storageType, unsigned outerModeIndex,
                            ArrayRef<RandomObjectPathElement> path) {
      ArrayAttr steps;
      if (!path.empty())
        steps = builder.getArrayAttr(llvm::map_to_vector(
            path, [&](const RandomObjectPathElement &element) -> Attribute {
              return objectStep(element);
            }));
      return sim::RandomNestedObjectAttr::get(
          context, field, cast<sim::ClassHandleType>(concreteType),
          cast<sim::ClassHandleType>(storageType), outerModeIndex, steps);
    };
    // IEEE 1800-2023 18.4: every element of a rand dynamic array, queue, or
    // associative array is randomized; an associative array keeps its keys.
    auto randomContainerElementType = [](Type type) -> Type {
      return TypeSwitch<Type, Type>(type)
          .Case<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
              [](auto container) { return container.getElementType(); })
          .Default(Type{});
    };
    SmallVector<RandomProperty, 0> properties;
    SmallVector<RandomContainerProperty> containerProperties;
    SmallVector<NestedObjectPlan, 0> nestedObjectPlans;
    SmallVector<RecursiveAliasGuard, 0> recursiveAliasGuards;
    SmallVector<Operation *> constraintRoots;
    SmallVector<EffectiveConstraintGroup> constraintGroups;
    semantic::SVSubroutineSymbolOp preRandomizeHook;
    semantic::SVSubroutineSymbolOp postRandomizeHook;
    auto hasConcreteClassCandidate =
        [&](semantic::ClassHandleType handleType) -> FailureOr<bool> {
      auto declaredClass =
          semanticClasses.find(handleType.getClassName().getLeafReference());
      if (declaredClass == semanticClasses.end())
        return failure();
      FailureOr<SmallVector<CompatibleConcreteClass>> candidates =
          getCompatibleConcreteClasses(declaredClass->second,
                                       "class-handle container analysis");
      if (failed(candidates))
        return failure();
      return !candidates->empty();
    };
    auto isInertClassHandleContainer =
        [&](Type semanticContainerType,
            Type loweredElementType) -> FailureOr<bool> {
      if (!isa<sim::ClassHandleType>(loweredElementType))
        return false;
      Type semanticElementType;
      if (auto array = dyn_cast<semantic::DynArrayType>(semanticContainerType))
        semanticElementType = array.getElementType();
      else if (auto queue =
                   dyn_cast<semantic::QueueType>(semanticContainerType))
        semanticElementType = queue.getElementType();
      else if (auto associative =
                   dyn_cast<semantic::AssocArrayType>(semanticContainerType))
        semanticElementType = associative.getElementType();
      auto elementHandle =
          dyn_cast_or_null<semantic::ClassHandleType>(semanticElementType);
      if (!elementHandle)
        return failure();
      FailureOr<bool> hasCandidate = hasConcreteClassCandidate(elementHandle);
      if (failed(hasCandidate))
        return failure();
      return !*hasCandidate;
    };
    auto getClassElementSource =
        [&](Type type) -> std::optional<ClassElementSource> {
      auto handle = dyn_cast<sim::ClassHandleType>(type);
      if (!handle)
        return std::nullopt;
      semantic::SVClassTypeOp declared;
      for (auto candidate : classes.sources)
        if (classes.symbols.lookup(candidate) ==
            handle.getClassName().getLeafReference()) {
          declared = candidate;
          break;
        }
      if (!declared)
        return std::nullopt;
      auto concrete =
          getCompatibleConcreteClasses(declared, "class element planning");
      if (failed(concrete) || concrete->size() != 1 ||
          concrete->front().classType != declared)
        return std::nullopt;
      SmallVector<semantic::SVClassTypeOp> lineage;
      if (failed(collectClassHierarchy(declared, lineage,
                                       "class element planning")))
        return std::nullopt;
      std::optional<ClassElementSource> result;
      for (auto owner : lineage)
        for (Operation *member : getChildren(owner)) {
          if (isa<semantic::SVConstraintBlockSymbolOp>(member))
            return std::nullopt;
          if (auto method = getClassMethod(member);
              method && method.getIsPrePostRandomize().value_or(false) &&
              !method.getIsBuiltin().value_or(false))
            return std::nullopt;
          auto leaf = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
          if (!leaf || leaf.getRandMode() == semantic::SVRandMode::None)
            continue;
          if (result ||
              leaf.getLifetime() == semantic::SVVariableLifetime::Static ||
              leaf.getRandMode() != semantic::SVRandMode::Rand)
            return std::nullopt;
          auto normalized = getNormalizedSemanticType(leaf);
          if (failed(normalized) || !sim::getPackedWidth(*normalized) ||
              !classFieldSymbols.contains(leaf))
            return std::nullopt;
          result = ClassElementSource{leaf, *normalized, 0};
        }
      return result;
    };
    if (hasInlineConstraints)
      for (auto [index, child] : llvm::enumerate(callChildren))
        if (index != receiverIndex && isa<semantic::SVConstraintListOp>(child))
          constraintRoots.push_back(child);
    unsigned randomPropertyIndex = 0;
    for (semantic::SVClassTypeOp classType : hierarchy) {
      for (Operation *member : getChildren(classType)) {
        if (semantic::SVSubroutineSymbolOp method = getClassMethod(member);
            method && method.getIsPrePostRandomize().value_or(false) &&
            !method.getIsBuiltin().value_or(false)) {
          StringRef name = method.getName().value_or("");
          std::optional<Type> methodType = method.getSemanticType();
          auto subroutineType =
              methodType ? dyn_cast<semantic::SubroutineType>(*methodType)
                         : semantic::SubroutineType{};
          auto signature =
              subroutineType
                  ? dyn_cast<FunctionType>(subroutineType.getSignature())
                  : FunctionType{};
          if (method.getIsStatic().value_or(false) ||
              method.getSubroutineKind() !=
                  semantic::SVSubroutineKind::Function ||
              !signature || signature.getNumInputs() != 0 ||
              signature.getNumResults() != 1 ||
              !isa<semantic::VoidType>(signature.getResult(0))) {
            emitError(getSemanticLocation(method))
                << "randomization hooks must be void instance functions "
                   "without arguments";
            invalid = true;
          } else if (name == "pre_randomize") {
            preRandomizeHook = method;
          } else if (name == "post_randomize") {
            postRandomizeHook = method;
          } else {
            emitError(getSemanticLocation(method))
                << "unknown randomization lifecycle hook " << name;
            invalid = true;
          }
          continue;
        }
        if (auto property =
                dyn_cast<semantic::SVClassPropertySymbolOp>(member)) {
          unsigned modeIndex = randomPropertyIndex;
          auto structMembers =
              sim::get<sim::metadata::RandomStructMembers>(property);
          if (property.getRandMode() != semantic::SVRandMode::None) {
            ++randomPropertyIndex;
            if (structMembers)
              randomPropertyIndex += structMembers.size();
          }
          bool isStatic =
              property.getLifetime() == semantic::SVVariableLifetime::Static;
          if (explicitPropertyList
                  ? !explicitProperties.contains(property)
                  : property.getRandMode() == semantic::SVRandMode::None)
            continue;
          FailureOr<Type> type = getNormalizedSemanticType(property);
          if (failed(type)) {
            invalid = true;
            continue;
          }
          FlatSymbolRefAttr field;
          StringAttr referencePath;
          if (isStatic) {
            StringRef path = getHierarchyName(property);
            auto descriptor = descriptors.find(path);
            if (path.empty() || descriptor == descriptors.end() ||
                descriptor->second.kind != DescriptorInfo::Kind::Storage) {
              emitError(getSemanticLocation(property))
                  << "static random property has no class-wide storage "
                     "descriptor";
              invalid = true;
              continue;
            }
            referencePath = builder.getStringAttr(path);
          } else {
            field = classFieldSymbols.lookup(property);
          }
          if (structMembers) {
            if (modeIndex >= 64 || structMembers.size() >= 64) {
              emitError(getSemanticLocation(property))
                  << "random structure members exceed the 64-bit rand_mode "
                     "inventory";
              invalid = true;
              continue;
            }
            IntegerAttr modeStorage;
            if (isStatic &&
                property.getRandMode() != semantic::SVRandMode::None)
              modeStorage =
                  sim::get<sim::metadata::StaticRandomModeStorage>(property);
            for (auto [index, member] : llvm::enumerate(
                     structMembers.getAsRange<sim::RandomStructMemberAttr>())) {
              Type memberType = member.getType();
              Type semanticType = member.getSemanticType();
              Type containerType =
                  isa<sim::DynamicArrayType, sim::QueueType>(memberType)
                      ? memberType
                      : Type{};
              bool randc = member.getIsRandC();
              if (containerType && !randc) {
                memberType = builder.getI32Type();
                semanticType = semantic::IntegralType::get(
                    context, 32, true, false, 31, 0,
                    semantic::SVIntegralFlavor::Int);
              }
              auto width = getRandomPropertyWidth(memberType);
              auto cyclicWidth = sim::getPackedWidth(memberType);
              if (auto layout = getFixedRandomArrayLayout(memberType))
                cyclicWidth = layout->elementWidth;
              unsigned memberMode = member.getModeIndex();
              if (!width || *width == 0 || memberMode >= 64 ||
                  (randc && (!cyclicWidth || *cyclicWidth > 32))) {
                emitError(getSemanticLocation(property))
                    << "random structure members currently require fixed "
                       "integral values, IEEE real values or integral "
                       "arrays; randc members require "
                       "integral leaves no wider than 32 bits";
                invalid = true;
                continue;
              }
              SmallVector<RandomSubdomain> domains;
              if (containerType) {
                RandomSubdomain nonnegative;
                nonnegative.offset = 31;
                nonnegative.width = 1;
                nonnegative.patterns.push_back({APInt(1, 1), APInt(1, 0)});
                domains.push_back(std::move(nonnegative));
              } else if (failed(collectRandomSubdomains(
                             semanticType, 0, domains,
                             getSemanticLocation(property)))) {
                invalid = true;
                continue;
              }
              // A member's randc state is class fields for instance properties
              // and storage paths for static ones.
              sim::RandomCycleStateAttr cycle = member.getCycle();
              bool instanceCycle = cycle && cycle.isInstanceState();
              auto key = instanceCycle ? cast<FlatSymbolRefAttr>(cycle.getKey())
                                       : FlatSymbolRefAttr{};
              auto position = instanceCycle
                                  ? cast<FlatSymbolRefAttr>(cycle.getPosition())
                                  : FlatSymbolRefAttr{};
              auto keyPath = cycle && !instanceCycle
                                 ? cast<StringAttr>(cycle.getKey())
                                 : StringAttr{};
              auto positionPath = cycle && !instanceCycle
                                      ? cast<StringAttr>(cycle.getPosition())
                                      : StringAttr{};
              properties.push_back(
                  {property,
                   field,
                   referencePath,
                   memberType,
                   *width,
                   memberMode,
                   static_cast<bool>(containerType),
                   containerType,
                   0,
                   false,
                   {},
                   {},
                   {},
                   0,
                   isSignedSemanticType(semanticType),
                   randc,
                   key,
                   position,
                   keyPath,
                   positionPath,
                   modeStorage,
                   std::move(domains),
                   {},
                   member.getPath(),
                   *type,
                   isStatic ||
                           property.getRandMode() == semantic::SVRandMode::None
                       ? 0
                       : uint64_t{1} << modeIndex,
                   member,
                   isStatic ? (uint64_t{1} << (index + 1)) | 1 : UINT64_MAX});
            }
            continue;
          }
          if (Type elementType = randomContainerElementType(*type)) {
            if (isStatic) {
              emitError(getSemanticLocation(property))
                  << "static random dynamic containers are not executable "
                     "yet";
              invalid = true;
              continue;
            }
            if (property.getRandMode() == semantic::SVRandMode::RandC) {
              emitError(getSemanticLocation(property))
                  << "randc dynamic containers require per-element cyclic "
                     "state";
              invalid = true;
              continue;
            }
            if (isa<sim::ClassHandleType>(elementType)) {
              FailureOr<bool> inert = isInertClassHandleContainer(
                  property.getSemanticType().value_or(Type{}), elementType);
              if (failed(inert)) {
                emitError(getSemanticLocation(property))
                    << "random class-handle container has no analyzable "
                       "element class";
                invalid = true;
                continue;
              }
              if (*inert) {
                containerProperties.push_back({property,
                                               field,
                                               *type,
                                               elementType,
                                               0,
                                               modeIndex,
                                               {},
                                               {},
                                               {},
                                               0,
                                               {},
                                               true});
                continue;
              }
            }
            if (auto object = getClassElementSource(elementType)) {
              RandomContainerProperty container{
                  property,
                  field,
                  *type,
                  elementType,
                  *sim::getPackedWidth(object->type),
                  modeIndex};
              container.classElement = object;
              containerProperties.push_back(std::move(container));
              continue;
            }
            std::optional<unsigned> elementWidth =
                sim::getPackedWidth(elementType);
            // Integral widths are not limited to one RNG word
            // (18.4, lrm-2023.txt:34395–34405).
            if (!elementWidth || *elementWidth == 0) {
              emitError(getSemanticLocation(property))
                  << "random dynamic container elements must be packed "
                     "integral values";
              invalid = true;
              continue;
            }
            containerProperties.push_back({property, field, *type, elementType,
                                           *elementWidth, modeIndex});
            continue;
          }
          if (auto objectType = dyn_cast<sim::ClassHandleType>(*type)) {
            if (isStatic) {
              emitError(getSemanticLocation(property))
                  << "static rand object handles are not executable yet";
              invalid = true;
              continue;
            }
            if (property.getRandMode() == semantic::SVRandMode::RandC) {
              emitError(getSemanticLocation(property))
                  << "object handles cannot be declared randc";
              invalid = true;
              continue;
            }
            auto semanticObjectType = dyn_cast<semantic::ClassHandleType>(
                property.getSemanticType().value_or(Type{}));
            auto declaredClass =
                semanticObjectType
                    ? semanticClasses.find(
                          semanticObjectType.getClassName().getLeafReference())
                    : semanticClasses.end();
            SmallVector<semantic::SVClassTypeOp> concreteClasses;
            if (declaredClass != semanticClasses.end()) {
              FailureOr<SmallVector<CompatibleConcreteClass>> candidates =
                  getCompatibleConcreteClasses(declaredClass->second,
                                               "nested object randomization");
              if (failed(candidates)) {
                invalid = true;
                return true;
              }
              for (const CompatibleConcreteClass &candidate : *candidates)
                concreteClasses.push_back(candidate.classType);
            }
            size_t unfilteredConcreteClassCount = concreteClasses.size();
            llvm::erase_if(concreteClasses,
                           [&](semantic::SVClassTypeOp candidate) {
                             FailureOr<bool> hasBehavior =
                                 hasObservableRandomizationBehavior(candidate);
                             if (failed(hasBehavior)) {
                               invalid = true;
                               return false;
                             }
                             return !*hasBehavior;
                           });
            if (invalid)
              return true;
            bool hasBehaviorlessCandidate =
                concreteClasses.size() != unfilteredConcreteClassCount;
            // A non-null object with no rand state, active constraints, or
            // lifecycle hooks contributes exactly the same singleton solution
            // as a null rand handle. It therefore belongs to the default
            // branch and must not multiply the active-object plan space.
            if (concreteClasses.empty())
              continue;
            sim::RandomNestedSelectionAttr selectedPlan;
            if (auto selectedPlans =
                    sim::get<sim::metadata::RandomizeNestedPlans>(call))
              for (auto selected :
                   selectedPlans.getAsRange<sim::RandomNestedSelectionAttr>())
                if (!selected.getPath() && selected.getField() == field) {
                  selectedPlan = selected;
                  break;
                }
            bool selectedProperty = static_cast<bool>(selectedPlan);
            if ((concreteClasses.size() != 1 || hasBehaviorlessCandidate) &&
                !selectedProperty) {
              struct NestedDynamicPlan {
                semantic::SVClassTypeOp classType;
                unsigned depth;
              };
              SmallVector<NestedDynamicPlan> dynamicPlans;
              for (semantic::SVClassTypeOp candidate : concreteClasses) {
                SmallVector<semantic::SVClassTypeOp> candidateHierarchy;
                if (failed(collectClassHierarchy(
                        candidate, candidateHierarchy,
                        "nested object randomization dispatch"))) {
                  invalid = true;
                  return true;
                }
                dynamicPlans.push_back(
                    {candidate,
                     static_cast<unsigned>(candidateHierarchy.size())});
              }
              llvm::sort(dynamicPlans, [&](const NestedDynamicPlan &lhs,
                                           const NestedDynamicPlan &rhs) {
                if (lhs.depth != rhs.depth)
                  return lhs.depth > rhs.depth;
                return classSymbols.lookup(lhs.classType).getValue() <
                       classSymbols.lookup(rhs.classType).getValue();
              });
              SmallVector<semantic::SVCallExpressionOp> alternatives;
              auto addSelection = [&](semantic::SVCallExpressionOp alternative,
                                      FlatSymbolRefAttr dynamicClass) {
                SmallVector<Attribute> selections;
                if (auto existing =
                        sim::get<sim::metadata::RandomizeNestedPlans>(
                            alternative))
                  llvm::append_range(selections, existing);
                selections.push_back(sim::RandomNestedSelectionAttr::get(
                    context, field, ArrayAttr{}, dynamicClass));
                sim::set<sim::metadata::RandomizeNestedPlans>(
                    alternative, builder.getArrayAttr(selections));
              };
              for (const NestedDynamicPlan &plan : dynamicPlans) {
                auto alternative =
                    cast<semantic::SVCallExpressionOp>(call->clone());
                addSelection(
                    alternative,
                    FlatSymbolRefAttr::get(
                        context,
                        classSymbols.lookup(plan.classType).getValue()));
                alternatives.push_back(alternative);
              }
              auto nullAlternative =
                  cast<semantic::SVCallExpressionOp>(call->clone());
              addSelection(nullAlternative, {});
              alternatives.push_back(nullAlternative);
              OpBuilder alternativeBuilder =
                  OpBuilder::atBlockEnd(&call->getRegion(0).front());
              for (semantic::SVCallExpressionOp alternative : alternatives) {
                alternativeBuilder.insert(alternative);
                freezeRandomizeContract(alternative);
              }
              sim::mark<sim::metadata::RandomizeNestedDispatch>(call);
              sim::set<sim::metadata::RandomizeNestedDispatchField>(call,
                                                                    field);
              sim::set<sim::metadata::RandomizeNestedDispatchStorageType>(
                  call, TypeAttr::get(objectType));
              sim::set<sim::metadata::RandomReceiverIndex>(
                  call, builder.getI32IntegerAttr(receiverIndex));
              if (explicitPropertyList) {
                for (Operation *argument : explicitPropertyArguments)
                  argument->erase();
                call->setAttr("argument_count", builder.getI64IntegerAttr(1));
                call->setAttr("defaulted_arguments",
                              builder.getDenseI64ArrayAttr({0}));
              }
              return true;
            }
            if (selectedProperty && !selectedPlan.getTarget())
              continue;
            if (selectedProperty) {
              FlatSymbolRefAttr selectedClass = selectedPlan.getTarget();
              auto selected = llvm::find_if(
                  concreteClasses, [&](semantic::SVClassTypeOp candidate) {
                    return selectedClass &&
                           classSymbols.lookup(candidate).getValue() ==
                               selectedClass.getValue();
                  });
              if (selected == concreteClasses.end()) {
                emitError(getSemanticLocation(property))
                    << "nested randomization alternative has an invalid "
                       "dynamic class";
                invalid = true;
                continue;
              }
              concreteClasses.assign(1, *selected);
            }
            if (concreteClasses.empty()) {
              emitError(getSemanticLocation(property))
                  << "rand object handle has no concrete dynamic class in "
                     "the closed-world hierarchy";
              invalid = true;
              continue;
            }
            SmallVector<semantic::SVClassTypeOp> nestedHierarchy;
            if (failed(collectClassHierarchy(concreteClasses.front(),
                                             nestedHierarchy,
                                             "nested object randomization"))) {
              invalid = true;
              continue;
            }
            bool unsupportedNestedSemantics = false;
            SmallVector<EffectiveConstraintGroup> nestedEffectiveConstraints;
            collectEffectiveConstraints(nestedHierarchy,
                                        nestedEffectiveConstraints);
            unsigned nestedModeIndex = 0;
            semantic::SVSubroutineSymbolOp nestedPreHook;
            semantic::SVSubroutineSymbolOp nestedPostHook;
            Type rootNestedConcreteType = sim::ClassHandleType::get(
                context,
                FlatSymbolRefAttr::get(
                    context,
                    classSymbols.lookup(concreteClasses.front()).getValue()));
            bool recursiveDispatchCreated = false;
            // IEEE 1800 active random objects are solved as one object graph;
            // recursively flatten eligible descendant leaves into this plan
            // instead of emitting sequential child randomize calls. Dynamic
            // dispatch and runtime object identity keep distinct paths to an
            // aliased object coherent. A recursive type cycle still needs a
            // runtime graph walk because static path expansion cannot know
            // whether the next edge is an alias or a fresh object.
            std::function<LogicalResult(semantic::SVClassPropertySymbolOp, Type,
                                        unsigned,
                                        SmallVector<RandomObjectPathElement>,
                                        llvm::SmallPtrSet<Operation *, 8>)>
                collectRecursiveObject;
            collectRecursiveObject =
                [&](semantic::SVClassPropertySymbolOp edgeProperty,
                    Type edgeStorageType, unsigned edgeModeIndex,
                    SmallVector<RandomObjectPathElement> path,
                    llvm::SmallPtrSet<Operation *, 8> ancestors)
                -> LogicalResult {
              auto semanticObjectType = dyn_cast<semantic::ClassHandleType>(
                  edgeProperty.getSemanticType().value_or(Type{}));
              auto declaredClass =
                  semanticObjectType
                      ? semanticClasses.find(semanticObjectType.getClassName()
                                                 .getLeafReference())
                      : semanticClasses.end();
              SmallVector<semantic::SVClassTypeOp> candidates;
              if (declaredClass != semanticClasses.end()) {
                FailureOr<SmallVector<CompatibleConcreteClass>> compatible =
                    getCompatibleConcreteClasses(
                        declaredClass->second,
                        "recursive nested object randomization");
                if (failed(compatible))
                  return failure();
                for (const CompatibleConcreteClass &candidate : *compatible)
                  candidates.push_back(candidate.classType);
              }
              SmallVector<Attribute> selectionPath{Attribute(field)};
              for (const RandomObjectPathElement &element : path)
                selectionPath.push_back(element.field);
              FlatSymbolRefAttr edgeField =
                  classFieldSymbols.lookup(edgeProperty);
              selectionPath.push_back(edgeField);
              ArrayAttr selectionPathAttr = builder.getArrayAttr(selectionPath);
              sim::RandomNestedSelectionAttr selectedPlan;
              if (auto selectedPlans =
                      sim::get<sim::metadata::RandomizeNestedPlans>(call))
                for (auto selected :
                     selectedPlans.getAsRange<sim::RandomNestedSelectionAttr>())
                  if (selected.getPath() == selectionPathAttr) {
                    selectedPlan = selected;
                    break;
                  }
              if (candidates.empty() && !selectedPlan) {
                emitError(getSemanticLocation(edgeProperty))
                    << "recursive rand object handle has no concrete "
                       "closed-world dynamic class";
                return failure();
              }
              if (candidates.size() != 1 && !selectedPlan) {
                struct RecursiveDynamicPlan {
                  semantic::SVClassTypeOp classType;
                  unsigned depth;
                };
                SmallVector<RecursiveDynamicPlan> dynamicPlans;
                for (semantic::SVClassTypeOp candidate : candidates) {
                  SmallVector<semantic::SVClassTypeOp> candidateHierarchy;
                  if (failed(collectClassHierarchy(
                          candidate, candidateHierarchy,
                          "recursive nested object dispatch")))
                    return failure();
                  // Null and a concrete object with no rand state,
                  // constraints, or lifecycle hooks have identical recursive
                  // randomization behavior: they contribute no variables or
                  // predicates and invoke no callbacks. Share one default
                  // dispatch alternative for every such concrete class.
                  FailureOr<bool> hasBehavior =
                      hasObservableRandomizationBehavior(candidate);
                  if (failed(hasBehavior))
                    return failure();
                  if (!*hasBehavior)
                    continue;
                  dynamicPlans.push_back(
                      {candidate,
                       static_cast<unsigned>(candidateHierarchy.size())});
                }
                llvm::sort(dynamicPlans, [&](const RecursiveDynamicPlan &lhs,
                                             const RecursiveDynamicPlan &rhs) {
                  if (lhs.depth != rhs.depth)
                    return lhs.depth > rhs.depth;
                  return classSymbols.lookup(lhs.classType).getValue() <
                         classSymbols.lookup(rhs.classType).getValue();
                });
                SmallVector<semantic::SVCallExpressionOp> alternatives;
                auto addSelection =
                    [&](semantic::SVCallExpressionOp alternative,
                        FlatSymbolRefAttr dynamicClass) {
                      SmallVector<Attribute> selections;
                      if (auto existing =
                              sim::get<sim::metadata::RandomizeNestedPlans>(
                                  alternative))
                        llvm::append_range(selections, existing);
                      selections.push_back(sim::RandomNestedSelectionAttr::get(
                          context, field, selectionPathAttr, dynamicClass));
                      sim::set<sim::metadata::RandomizeNestedPlans>(
                          alternative, builder.getArrayAttr(selections));
                    };
                for (const RecursiveDynamicPlan &plan : dynamicPlans) {
                  auto alternative =
                      cast<semantic::SVCallExpressionOp>(call->clone());
                  addSelection(
                      alternative,
                      FlatSymbolRefAttr::get(
                          context,
                          classSymbols.lookup(plan.classType).getValue()));
                  alternatives.push_back(alternative);
                }
                auto nullAlternative =
                    cast<semantic::SVCallExpressionOp>(call->clone());
                addSelection(nullAlternative, {});
                alternatives.push_back(nullAlternative);
                OpBuilder alternativeBuilder =
                    OpBuilder::atBlockEnd(&call->getRegion(0).front());
                for (semantic::SVCallExpressionOp alternative : alternatives) {
                  alternativeBuilder.insert(alternative);
                  freezeRandomizeContract(alternative);
                }
                // The dispatched object's path: intermediate steps name their
                // concrete class, the final field only its declared type.
                auto step = [&](FlatSymbolRefAttr stepField, Type storage,
                                Type concrete) -> Attribute {
                  return sim::RandomObjectStepAttr::get(
                      context, stepField, cast<sim::ClassHandleType>(storage),
                      cast_if_present<sim::ClassHandleType>(concrete),
                      std::nullopt);
                };
                SmallVector<Attribute> dispatchPath{
                    step(field, objectType, rootNestedConcreteType)};
                for (const RandomObjectPathElement &element : path)
                  dispatchPath.push_back(step(element.field,
                                              element.storageType,
                                              element.concreteType));
                dispatchPath.push_back(step(edgeField, edgeStorageType, {}));
                sim::mark<sim::metadata::RandomizeNestedDispatch>(call);
                sim::set<sim::metadata::RandomizeNestedDispatchField>(call,
                                                                      field);
                sim::set<sim::metadata::RandomizeNestedDispatchStorageType>(
                    call, TypeAttr::get(objectType));
                sim::set<sim::metadata::RandomizeNestedDispatchPath>(
                    call, builder.getArrayAttr(dispatchPath));
                sim::set<sim::metadata::RandomizeNestedDispatchSelectionPath>(
                    call, selectionPathAttr);
                sim::set<sim::metadata::RandomReceiverIndex>(
                    call, builder.getI32IntegerAttr(receiverIndex));
                if (explicitPropertyList) {
                  for (Operation *argument : explicitPropertyArguments)
                    argument->erase();
                  call->setAttr("argument_count", builder.getI64IntegerAttr(1));
                  call->setAttr("defaulted_arguments",
                                builder.getDenseI64ArrayAttr({0}));
                }
                recursiveDispatchCreated = true;
                return failure();
              }
              if (selectedPlan && !selectedPlan.getTarget())
                return success();
              if (selectedPlan) {
                FlatSymbolRefAttr selectedClass = selectedPlan.getTarget();
                auto selected = llvm::find_if(
                    candidates, [&](semantic::SVClassTypeOp candidate) {
                      return selectedClass &&
                             classSymbols.lookup(candidate).getValue() ==
                                 selectedClass.getValue();
                    });
                if (selected == candidates.end()) {
                  emitError(getSemanticLocation(edgeProperty))
                      << "recursive nested randomization alternative has an "
                         "invalid dynamic class";
                  return failure();
                }
                candidates.assign(1, *selected);
              }
              if (candidates.empty()) {
                emitError(getSemanticLocation(edgeProperty))
                    << "recursive rand object handle has no concrete "
                       "closed-world dynamic class";
                return failure();
              }
              semantic::SVClassTypeOp concreteClass = candidates.front();
              Type concreteType = sim::ClassHandleType::get(
                  context,
                  FlatSymbolRefAttr::get(
                      context, classSymbols.lookup(concreteClass).getValue()));
              if (!ancestors.insert(concreteClass).second) {
                // IEEE 1800-2017 18.5.9 defines the active random objects as
                // a set. A recursive edge that is null contributes nothing;
                // one that closes onto an already planned ancestor must not
                // duplicate that object's variables, constraints, or hooks.
                // Freeze a runtime identity guard instead of recursively
                // expanding the class type forever. A distinct object at the
                // repeated type is diagnosed at runtime until the fully
                // dynamic graph planner can instantiate another plan node.
                unsigned aliasDepth = 0;
                if (concreteType != rootNestedConcreteType) {
                  auto alias = llvm::find_if(
                      path, [&](const RandomObjectPathElement &element) {
                        return element.concreteType == concreteType;
                      });
                  if (alias == path.end()) {
                    emitError(getSemanticLocation(edgeProperty))
                        << "recursive rand object cycle has no matching "
                           "ancestor plan";
                    return failure();
                  }
                  aliasDepth = static_cast<unsigned>(
                                   std::distance(path.begin(), alias)) +
                               1;
                }
                path.push_back({classFieldSymbols.lookup(edgeProperty),
                                concreteType, edgeStorageType, edgeModeIndex});
                recursiveAliasGuards.push_back({field, rootNestedConcreteType,
                                                objectType, modeIndex,
                                                std::move(path), aliasDepth});
                return success();
              }
              SmallVector<semantic::SVClassTypeOp> recursiveHierarchy;
              if (failed(collectClassHierarchy(
                      concreteClass, recursiveHierarchy,
                      "recursive nested object randomization")))
                return failure();
              SmallVector<EffectiveConstraintGroup> recursiveConstraints;
              collectEffectiveConstraints(recursiveHierarchy,
                                          recursiveConstraints);
              semantic::SVSubroutineSymbolOp recursivePreHook;
              semantic::SVSubroutineSymbolOp recursivePostHook;
              for (semantic::SVClassTypeOp recursiveClass : recursiveHierarchy)
                for (Operation *member : getChildren(recursiveClass))
                  if (auto method = getClassMethod(member);
                      method &&
                      method.getIsPrePostRandomize().value_or(false) &&
                      !method.getIsBuiltin().value_or(false)) {
                    StringRef name = method.getName().value_or("");
                    std::optional<Type> methodType = method.getSemanticType();
                    auto subroutineType =
                        methodType
                            ? dyn_cast<semantic::SubroutineType>(*methodType)
                            : semantic::SubroutineType{};
                    auto signature = subroutineType
                                         ? dyn_cast<FunctionType>(
                                               subroutineType.getSignature())
                                         : FunctionType{};
                    if (method.getIsStatic().value_or(false) ||
                        method.getSubroutineKind() !=
                            semantic::SVSubroutineKind::Function ||
                        !signature || signature.getNumInputs() != 0 ||
                        signature.getNumResults() != 1 ||
                        !isa<semantic::VoidType>(signature.getResult(0))) {
                      emitError(getSemanticLocation(method))
                          << "recursive randomization hooks must be void "
                             "instance functions without arguments";
                      return failure();
                    }
                    if (name == "pre_randomize")
                      recursivePreHook = method;
                    else if (name == "post_randomize")
                      recursivePostHook = method;
                    else {
                      emitError(getSemanticLocation(method))
                          << "unknown recursive randomization lifecycle hook "
                          << name;
                      return failure();
                    }
                  }
              path.push_back({classFieldSymbols.lookup(edgeProperty),
                              concreteType, edgeStorageType, edgeModeIndex});
              if (!recursiveConstraints.empty() || recursivePreHook ||
                  recursivePostHook) {
                NestedObjectPlan recursivePlan{edgeProperty,
                                               field,
                                               rootNestedConcreteType,
                                               objectType,
                                               recursiveHierarchy,
                                               std::move(recursiveConstraints),
                                               {},
                                               modeIndex,
                                               recursivePreHook,
                                               recursivePostHook,
                                               path};
                nestedObjectPlans.push_back(std::move(recursivePlan));
              }
              unsigned recursiveModeIndex = 0;
              for (semantic::SVClassTypeOp recursiveClass :
                   recursiveHierarchy) {
                for (Operation *member : getChildren(recursiveClass)) {
                  auto recursiveProperty =
                      dyn_cast<semantic::SVClassPropertySymbolOp>(member);
                  if (!recursiveProperty || recursiveProperty.getRandMode() ==
                                                semantic::SVRandMode::None)
                    continue;
                  unsigned leafModeIndex = recursiveModeIndex++;
                  if (leafModeIndex >= 64) {
                    emitError(getSemanticLocation(recursiveProperty))
                        << "recursive rand object exceeds the 64-property "
                           "rand_mode boundary";
                    return failure();
                  }
                  FailureOr<Type> recursiveType =
                      getNormalizedSemanticType(recursiveProperty);
                  std::optional<Type> semanticRecursiveType =
                      recursiveProperty.getSemanticType();
                  if (failed(recursiveType) || !semanticRecursiveType ||
                      recursiveProperty.getRandMode() ==
                          semantic::SVRandMode::RandC ||
                      recursiveProperty.getLifetime() ==
                          semantic::SVVariableLifetime::Static) {
                    emitError(getSemanticLocation(recursiveProperty))
                        << "recursive rand object properties must be "
                           "non-static rand values";
                    return failure();
                  }
                  if (Type elementType =
                          randomContainerElementType(*recursiveType)) {
                    FailureOr<bool> inert = isInertClassHandleContainer(
                        *semanticRecursiveType, elementType);
                    if (failed(inert)) {
                      emitError(getSemanticLocation(recursiveProperty))
                          << "recursive random class-handle container has no "
                             "analyzable element class";
                      return failure();
                    }
                    if (*inert) {
                      containerProperties.push_back(
                          {recursiveProperty,
                           classFieldSymbols.lookup(recursiveProperty),
                           *recursiveType, elementType, 0, modeIndex, field,
                           rootNestedConcreteType, objectType, leafModeIndex,
                           path, true});
                      continue;
                    }
                    std::optional<unsigned> elementWidth =
                        sim::getPackedWidth(elementType);
                    if (!elementWidth || *elementWidth == 0) {
                      emitError(getSemanticLocation(recursiveProperty))
                          << "recursive random dynamic containers require "
                             "packed integral elements";
                      return failure();
                    }
                    containerProperties.push_back(
                        {recursiveProperty,
                         classFieldSymbols.lookup(recursiveProperty),
                         *recursiveType, elementType, *elementWidth, modeIndex,
                         field, rootNestedConcreteType, objectType,
                         leafModeIndex, path});
                    continue;
                  }
                  if (isa<sim::ClassHandleType>(*recursiveType)) {
                    if (failed(collectRecursiveObject(
                            recursiveProperty, *recursiveType, leafModeIndex,
                            path, ancestors)))
                      return failure();
                    continue;
                  }
                  std::optional<unsigned> width =
                      getRandomPropertyWidth(*recursiveType);
                  if (!width || *width == 0) {
                    emitError(getSemanticLocation(recursiveProperty))
                        << "recursive rand object leaves must have a fixed "
                           "integral or IEEE real bitstream";
                    return failure();
                  }
                  SmallVector<RandomSubdomain> domains;
                  if (failed(collectRandomSubdomains(
                          *semanticRecursiveType, 0, domains,
                          getSemanticLocation(recursiveProperty))))
                    return failure();
                  properties.push_back(
                      {recursiveProperty,
                       classFieldSymbols.lookup(recursiveProperty),
                       {},
                       *recursiveType,
                       *width,
                       modeIndex,
                       false,
                       {},
                       0,
                       false,
                       field,
                       rootNestedConcreteType,
                       objectType,
                       leafModeIndex,
                       isSignedSemanticType(*semanticRecursiveType),
                       false,
                       {},
                       {},
                       {},
                       {},
                       {},
                       std::move(domains),
                       path});
                }
              }
              return success();
            };
            llvm::SmallPtrSet<Operation *, 8> nestedAncestors;
            nestedAncestors.insert(concreteClasses.front());
            for (semantic::SVClassTypeOp nestedClass : nestedHierarchy) {
              for (Operation *nestedMember : getChildren(nestedClass)) {
                if (isa<semantic::SVConstraintBlockSymbolOp>(nestedMember)) {
                  continue;
                }
                if (auto method = getClassMethod(nestedMember);
                    method && method.getIsPrePostRandomize().value_or(false) &&
                    !method.getIsBuiltin().value_or(false)) {
                  StringRef name = method.getName().value_or("");
                  std::optional<Type> methodType = method.getSemanticType();
                  auto subroutineType =
                      methodType
                          ? dyn_cast<semantic::SubroutineType>(*methodType)
                          : semantic::SubroutineType{};
                  auto signature = subroutineType
                                       ? dyn_cast<FunctionType>(
                                             subroutineType.getSignature())
                                       : FunctionType{};
                  if (method.getIsStatic().value_or(false) ||
                      method.getSubroutineKind() !=
                          semantic::SVSubroutineKind::Function ||
                      !signature || signature.getNumInputs() != 0 ||
                      signature.getNumResults() != 1 ||
                      !isa<semantic::VoidType>(signature.getResult(0))) {
                    emitError(getSemanticLocation(method))
                        << "nested randomization hooks must be void instance "
                           "functions without arguments";
                    unsupportedNestedSemantics = true;
                  } else if (name == "pre_randomize") {
                    nestedPreHook = method;
                  } else if (name == "post_randomize") {
                    nestedPostHook = method;
                  } else {
                    emitError(getSemanticLocation(method))
                        << "unknown nested randomization lifecycle hook "
                        << name;
                    unsupportedNestedSemantics = true;
                  }
                  continue;
                }
                auto nestedProperty =
                    dyn_cast<semantic::SVClassPropertySymbolOp>(nestedMember);
                if (!nestedProperty ||
                    nestedProperty.getRandMode() == semantic::SVRandMode::None)
                  continue;
                unsigned childModeIndex = nestedModeIndex++;
                if (childModeIndex >= 64) {
                  emitError(getSemanticLocation(nestedProperty))
                      << "nested rand object exceeds the 64-property "
                         "rand_mode boundary";
                  unsupportedNestedSemantics = true;
                  continue;
                }
                FailureOr<Type> nestedType =
                    getNormalizedSemanticType(nestedProperty);
                std::optional<Type> semanticNestedType =
                    nestedProperty.getSemanticType();
                Type elementType = succeeded(nestedType)
                                       ? randomContainerElementType(*nestedType)
                                       : Type{};
                if (semanticNestedType && elementType) {
                  FailureOr<bool> inert = isInertClassHandleContainer(
                      *semanticNestedType, elementType);
                  if (failed(inert)) {
                    emitError(getSemanticLocation(nestedProperty))
                        << "nested random class-handle container has no "
                           "analyzable element class";
                    unsupportedNestedSemantics = true;
                    continue;
                  }
                  if (*inert &&
                      nestedProperty.getRandMode() !=
                          semantic::SVRandMode::RandC &&
                      nestedProperty.getLifetime() !=
                          semantic::SVVariableLifetime::Static) {
                    containerProperties.push_back(
                        {nestedProperty,
                         classFieldSymbols.lookup(nestedProperty),
                         *nestedType,
                         elementType,
                         0,
                         modeIndex,
                         field,
                         sim::ClassHandleType::get(
                             context,
                             FlatSymbolRefAttr::get(
                                 context,
                                 classSymbols.lookup(concreteClasses.front())
                                     .getValue())),
                         objectType,
                         childModeIndex,
                         {},
                         true});
                    continue;
                  }
                  std::optional<unsigned> elementWidth =
                      sim::getPackedWidth(elementType);
                  if (nestedProperty.getRandMode() ==
                          semantic::SVRandMode::RandC ||
                      nestedProperty.getLifetime() ==
                          semantic::SVVariableLifetime::Static ||
                      !elementWidth || *elementWidth == 0) {
                    emitError(getSemanticLocation(nestedProperty))
                        << "nested random dynamic containers must be "
                           "non-static rand containers of packed integral "
                           "values";
                    unsupportedNestedSemantics = true;
                    continue;
                  }
                  containerProperties.push_back(
                      {nestedProperty, classFieldSymbols.lookup(nestedProperty),
                       *nestedType, elementType, *elementWidth, modeIndex,
                       field,
                       sim::ClassHandleType::get(
                           context,
                           FlatSymbolRefAttr::get(
                               context,
                               classSymbols.lookup(concreteClasses.front())
                                   .getValue())),
                       objectType, childModeIndex});
                  continue;
                }
                if (succeeded(nestedType) && semanticNestedType &&
                    isa<sim::ClassHandleType>(*nestedType)) {
                  if (nestedProperty.getRandMode() ==
                          semantic::SVRandMode::RandC ||
                      nestedProperty.getLifetime() ==
                          semantic::SVVariableLifetime::Static) {
                    emitError(getSemanticLocation(nestedProperty))
                        << "recursive rand object handles must be non-static "
                           "rand values";
                    unsupportedNestedSemantics = true;
                  } else if (failed(collectRecursiveObject(
                                 nestedProperty, *nestedType, childModeIndex,
                                 {}, nestedAncestors))) {
                    if (recursiveDispatchCreated)
                      return true;
                    unsupportedNestedSemantics = true;
                  }
                  continue;
                }
                // Fixed arrays remain rand inside a rand object handle
                // (18.4, lrm-2023.txt:34395–34400,34427–34430).
                std::optional<unsigned> nestedWidth =
                    succeeded(nestedType) ? getRandomPropertyWidth(*nestedType)
                                          : std::nullopt;
                if (failed(nestedType) || !semanticNestedType || !nestedWidth ||
                    *nestedWidth == 0 ||
                    nestedProperty.getRandMode() ==
                        semantic::SVRandMode::RandC ||
                    nestedProperty.getLifetime() ==
                        semantic::SVVariableLifetime::Static) {
                  emitError(getSemanticLocation(nestedProperty))
                      << "nested rand object properties must be non-static "
                         "rand values with fixed integral or IEEE real "
                         "bitstreams";
                  unsupportedNestedSemantics = true;
                  continue;
                }
                SmallVector<RandomSubdomain> nestedDomains;
                if (failed(collectRandomSubdomains(
                        *semanticNestedType, 0, nestedDomains,
                        getSemanticLocation(nestedProperty)))) {
                  emitError(getSemanticLocation(nestedProperty))
                      << "nested rand object property has an unsupported "
                         "finite domain";
                  unsupportedNestedSemantics = true;
                  continue;
                }
                properties.push_back(
                    {nestedProperty,
                     classFieldSymbols.lookup(nestedProperty),
                     {},
                     *nestedType,
                     *nestedWidth,
                     modeIndex,
                     false,
                     {},
                     0,
                     false,
                     field,
                     sim::ClassHandleType::get(
                         context,
                         FlatSymbolRefAttr::get(
                             context,
                             classSymbols.lookup(concreteClasses.front())
                                 .getValue())),
                     objectType,
                     childModeIndex,
                     isSignedSemanticType(*semanticNestedType),
                     false,
                     {},
                     {},
                     {},
                     {},
                     {},
                     std::move(nestedDomains)});
              }
            }
            NestedObjectPlan nestedPlan{
                property,
                field,
                sim::ClassHandleType::get(
                    context,
                    FlatSymbolRefAttr::get(
                        context, classSymbols.lookup(concreteClasses.front())
                                     .getValue())),
                objectType,
                nestedHierarchy,
                {},
                {},
                modeIndex,
                nestedPreHook,
                nestedPostHook,
                {}};
            nestedPlan.constraintGroups = std::move(nestedEffectiveConstraints);
            nestedObjectPlans.push_back(std::move(nestedPlan));
            if (unsupportedNestedSemantics)
              invalid = true;
            continue;
          }
          std::optional<unsigned> width = getRandomPropertyWidth(*type);
          if (!width || *width == 0 || (!field && !referencePath)) {
            emitError(getSemanticLocation(property))
                << "random properties must have fixed integral bitstreams "
                   "or IEEE real types";
            invalid = true;
            continue;
          }
          bool isRandC = property.getRandMode() == semantic::SVRandMode::RandC;
          FlatSymbolRefAttr randcKeyField =
              randcKeyFieldSymbols.lookup(property);
          FlatSymbolRefAttr randcPositionField =
              randcPositionFieldSymbols.lookup(property);
          StringAttr randcKeyPath;
          StringAttr randcPositionPath;
          IntegerAttr randomModeStorage;
          if (isStatic &&
              property.getRandMode() != semantic::SVRandMode::None) {
            randomModeStorage =
                sim::get<sim::metadata::StaticRandomModeStorage>(property);
            if (!randomModeStorage ||
                randomModeStorage.getValue().isNegative() ||
                randomModeStorage.getValue().getActiveBits() > 63) {
              emitError(getSemanticLocation(property))
                  << "static random property has no valid shared rand_mode "
                     "storage";
              invalid = true;
              continue;
            }
          }
          if (isRandC && isStatic) {
            auto state = staticRandCStatePaths.find(property);
            if (state != staticRandCStatePaths.end()) {
              randcKeyPath = builder.getStringAttr(state->second.key);
              randcPositionPath = builder.getStringAttr(state->second.position);
            }
          }
          auto cyclicWidth = sim::getPackedWidth(*type);
          if (auto layout = getFixedRandomArrayLayout(*type))
            cyclicWidth = layout->elementWidth;
          if (isRandC && ((!cyclicWidth || *cyclicWidth > 32) ||
                          ((!randcKeyField || !randcPositionField) &&
                           (!randcKeyPath || !randcPositionPath)))) {
            emitError(getSemanticLocation(property))
                << (isa<sim::UnpackedArrayType>(*type)
                        ? "randc array leaves must be integral values no wider "
                          "than 32 bits"
                        : "randc properties must be packed integral values no "
                          "wider than 32 bits");
            invalid = true;
            continue;
          }
          std::optional<Type> semanticPropertyType = property.getSemanticType();
          SmallVector<RandomSubdomain> domains;
          if (!semanticPropertyType ||
              failed(collectRandomSubdomains(*semanticPropertyType, 0, domains,
                                             getSemanticLocation(property)))) {
            emitError(getSemanticLocation(property))
                << "random property has a finite domain that cannot be "
                   "represented by the executable randomization plan";
            invalid = true;
            continue;
          }
          properties.push_back({property,
                                field,
                                referencePath,
                                *type,
                                *width,
                                modeIndex,
                                false,
                                {},
                                0,
                                false,
                                {},
                                {},
                                {},
                                0,
                                isSignedSemanticType(*semanticPropertyType),
                                isRandC,
                                randcKeyField,
                                randcPositionField,
                                randcKeyPath,
                                randcPositionPath,
                                randomModeStorage,
                                std::move(domains)});
          continue;
        }
      }
    }
    if (randomPropertyIndex > 64) {
      emitError(getSemanticLocation(call))
          << "the executable rand_mode boundary is 64 effective random "
             "properties";
      invalid = true;
      return true;
    }
    auto freezeHook = [&](semantic::SVSubroutineSymbolOp hook)
        -> FailureOr<sim::RandomizeHookAttr> {
      if (!hook)
        return sim::RandomizeHookAttr{};
      auto callee = directCalleeNames.find(hook);
      semantic::SVClassTypeOp owner = getOwningClass(hook);
      StringAttr ownerSymbol =
          owner ? classSymbols.lookup(owner) : StringAttr{};
      if (callee == directCalleeNames.end() || !ownerSymbol) {
        emitError(getSemanticLocation(hook))
            << "randomization hook has no executable class method";
        return failure();
      }
      return sim::RandomizeHookAttr::get(
          context, FlatSymbolRefAttr::get(context, callee->second),
          FlatSymbolRefAttr::get(context, ownerSymbol.getValue()),
          FlatSymbolRefAttr::get(context, hook.getSymName()), ArrayAttr{},
          ArrayAttr{});
    };
    FailureOr<sim::RandomizeHookAttr> preHook = freezeHook(preRandomizeHook);
    FailureOr<sim::RandomizeHookAttr> postHook = freezeHook(postRandomizeHook);
    if (failed(preHook) || failed(postHook))
      invalid = true;
    if (succeeded(preHook) && *preHook)
      sim::set<sim::metadata::RandomPreHook>(call, *preHook);
    if (succeeded(postHook) && *postHook)
      sim::set<sim::metadata::RandomPostHook>(call, *postHook);
    collectEffectiveConstraints(hierarchy, constraintGroups);
    unsigned containerGroupCount = constraintGroups.size();
    for (NestedObjectPlan &plan : nestedObjectPlans) {
      for (const EffectiveConstraintGroup &group : plan.constraintGroups) {
        plan.globalConstraintIndices.push_back(constraintGroups.size());
        constraintGroups.push_back(group);
      }
    }
    // IEEE 1800-2023 18.5.13.1: constraints in contained objects have lower
    // priority than all constraints of their container, and objects whose
    // handles are declared later have higher priority. Order executable
    // bodies, which assign soft priorities, by a post-order walk of the
    // contained-object handle paths, then the container's own blocks. Plans
    // are collected with sibling handles in declaration order.
    SmallVector<unsigned> executableGroupOrder;
    {
      struct PathNode {
        llvm::SmallDenseMap<Attribute, unsigned, 4> children;
        SmallVector<unsigned> childOrder;
        SmallVector<unsigned> plans;
      };
      SmallVector<PathNode> nodes(1);
      for (auto [planIndex, plan] : llvm::enumerate(nestedObjectPlans)) {
        SmallVector<Attribute> path{plan.field};
        for (const RandomObjectPathElement &element : plan.nestedObjectPath)
          path.push_back(element.field);
        unsigned node = 0;
        for (Attribute step : path) {
          auto [found, inserted] =
              nodes[node].children.try_emplace(step, nodes.size());
          unsigned child = found->second;
          if (inserted) {
            nodes[node].childOrder.push_back(child);
            nodes.emplace_back();
          }
          node = child;
        }
        nodes[node].plans.push_back(planIndex);
      }
      SmallVector<std::pair<unsigned, bool>> pending{{0, false}};
      while (!pending.empty()) {
        auto [node, visited] = pending.pop_back_val();
        if (!visited) {
          pending.push_back({node, true});
          for (unsigned child : llvm::reverse(nodes[node].childOrder))
            pending.push_back({child, false});
          continue;
        }
        for (unsigned planIndex : nodes[node].plans)
          llvm::append_range(
              executableGroupOrder,
              nestedObjectPlans[planIndex].globalConstraintIndices);
      }
      for (unsigned index = 0; index != containerGroupCount; ++index)
        executableGroupOrder.push_back(index);
    }
    if (constraintGroups.size() > 64) {
      emitError(getSemanticLocation(call))
          << "the executable constraint_mode boundary is 64 effective "
             "constraint blocks";
      invalid = true;
      return true;
    }
    FailureOr<SmallVector<int64_t>> staticConstraintStorages =
        collectStaticConstraintStorages(constraintGroups,
                                        getSemanticLocation(call));
    if (failed(staticConstraintStorages)) {
      invalid = true;
      return true;
    }
    llvm::DenseMap<Operation *, unsigned> constraintIndices;
    llvm::DenseMap<Operation *, SmallVector<unsigned>> constraintRootIndices;
    for (auto [index, group] : llvm::enumerate(constraintGroups)) {
      for (semantic::SVConstraintBlockSymbolOp constraint : group)
        constraintIndices[constraint] = index;
    }
    // Stable mode-bit order follows the first base declaration of each named
    // block. Executable body and soft-priority order instead follow active
    // source declaration order, with every derived declaration after all base
    // declarations and contained objects before their container. Keep those
    // two orderings deliberately separate.
    for (unsigned groupIndex : executableGroupOrder) {
      const EffectiveConstraintGroup &group = constraintGroups[groupIndex];
      for (semantic::SVConstraintBlockSymbolOp constraint : group) {
        if (constraint.getIsPure().value_or(false)) {
          emitError(getSemanticLocation(constraint))
              << "effective pure constraint block has no concrete "
                 "implementation";
          invalid = true;
          continue;
        }
        bool foundBody = false;
        for (Operation *child : getChildren(constraint))
          if (isa<semantic::SVConstraintListOp>(child)) {
            foundBody = true;
            constraintRoots.push_back(child);
            constraintRootIndices[child].push_back(groupIndex);
          }
        // IEEE 1800-2023 18.5.1: bound external bodies behave like ordinary
        // bodies. An undefined implicit prototype is an empty constraint;
        // an explicit extern prototype must have a resolved body.
        if (!foundBody && constraint.getIsExplicitExtern().value_or(false)) {
          emitError(getSemanticLocation(constraint))
              << "explicit extern constraint block has no resolved body";
          invalid = true;
        }
      }
    }
    for (RandomContainerProperty &property : containerProperties) {
      if (property.classElement)
        continue;
      bool referenced = llvm::any_of(constraintRoots, [&](Operation *root) {
        bool found = false;
        root->walk([&](Operation *nested) {
          auto reference =
              nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
          if (reference && reference.getLeafReference() ==
                               property.source->getAttrOfType<StringAttr>(
                                   SymbolTable::getSymbolAttrName()))
            found = true;
        });
        return found;
      });
      if (isa<sim::AssocArrayType>(property.type))
        continue;
      if (referenced) {
        uint64_t constraintMask = 0;
        bool unconditionalConstraint = false;
        for (Operation *root : constraintRoots) {
          bool rootReferences = false;
          root->walk([&](Operation *nested) {
            auto reference =
                nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
            if (reference && reference.getLeafReference() ==
                                 property.source->getAttrOfType<StringAttr>(
                                     SymbolTable::getSymbolAttrName()))
              rootReferences = true;
          });
          if (!rootReferences)
            continue;
          auto block =
              root->getParentOfType<semantic::SVConstraintBlockSymbolOp>();
          auto index =
              block ? constraintIndices.find(block) : constraintIndices.end();
          if (index == constraintIndices.end())
            unconditionalConstraint = true;
          else
            constraintMask |= uint64_t{1} << index->second;
        }
        RandomSubdomain nonnegative;
        nonnegative.offset = 31;
        nonnegative.width = 1;
        nonnegative.patterns.push_back({APInt(1, 1), APInt(1, 0)});
        properties.push_back({property.source,
                              property.field,
                              {},
                              builder.getI32Type(),
                              32,
                              property.modeIndex,
                              true,
                              property.type,
                              constraintMask,
                              unconditionalConstraint,
                              property.nestedObjectField,
                              property.nestedObjectType,
                              property.nestedObjectStorageType,
                              property.nestedModeIndex,
                              true,
                              false,
                              {},
                              {},
                              {},
                              {},
                              {},
                              {std::move(nonnegative)},
                              property.nestedObjectPath});
      }
    }
    llvm::DenseMap<Operation *, unsigned> randomIndices;
    for (auto [index, property] : llvm::enumerate(properties))
      if (!property.storagePath)
        randomIndices[property.source] = index;

    // A declaration template is an exact replacement for the class-owned
    // constraint roots only when this invocation's active object graph is the
    // exact receiver. Inline constraints and recursively randomized members
    // still require call-local composition, while active static rand properties
    // need a storage-to-variable binding that the current scalar plan does not
    // carry. Keep every such case on the complete legacy path.
    sim::SimClassDeclOp exactDeclaration =
        classes.declarations.lookup(foundClass->second);
    FlatSymbolRefAttr constraintTemplate =
        exactDeclaration ? exactDeclaration.getRandomConstraintTemplateAttr()
                         : FlatSymbolRefAttr{};
    bool templateEligible =
        constraintTemplate && !hasInlineConstraints &&
        nestedObjectPlans.empty() && containerProperties.empty() &&
        recursiveAliasGuards.empty() &&
        llvm::all_of(properties, [](const RandomProperty &property) {
          return property.field && !property.referencePath &&
                 !property.isContainerSize && !property.nestedObjectField &&
                 !property.storagePath &&
                 !getRandomRealElementType(property.type);
        });
    if (templateEligible) {
      sim::set<sim::metadata::RandomizeConstraintTemplate>(call,
                                                           constraintTemplate);
      // The template contains the complete effective class constraint set.
      // Clearing the borrowed declaration roots prevents the clone/expand and
      // annotation stages below from manufacturing a call-local copy.
      constraintRoots.clear();
    }

    // Clone declaration-owned constraints into the call before expanding
    // function calls. A dynamic randomize dispatch has one frozen call per
    // concrete class, so mutating the shared class declaration would leak one
    // plan's virtual resolution and state annotations into every other plan.
    OpBuilder constraintBuilder =
        OpBuilder::atBlockEnd(&call->getRegion(0).front());
    llvm::DenseMap<Operation *, unsigned> nextConstraintRootIndex;
    for (Operation *&root : constraintRoots) {
      if (root->getParentOfType<semantic::SVCallExpressionOp>() == call)
        continue;
      Operation *source = root;
      Operation *cloned = constraintBuilder.clone(*source);
      auto indices = constraintRootIndices.find(source);
      if (indices != constraintRootIndices.end()) {
        unsigned &next = nextConstraintRootIndex[source];
        if (next >= indices->second.size()) {
          emitError(getSemanticLocation(source))
              << "constraint root has inconsistent per-instance identity";
          invalid = true;
          return true;
        }
        sim::set<sim::metadata::RandomConstraintBlock>(
            cloned, builder.getI32IntegerAttr(indices->second[next++]));
      }
      root = cloned;
    }

    auto getNestedConstraintOwner = [&](Operation *root) -> NestedObjectPlan * {
      auto index = sim::get<sim::metadata::RandomConstraintBlock>(root);
      if (!index || index.getValue().isNegative() ||
          index.getValue().getActiveBits() > 32)
        return nullptr;
      unsigned value = index.getValue().getZExtValue();
      for (NestedObjectPlan &plan : nestedObjectPlans)
        if (llvm::is_contained(plan.globalConstraintIndices, value))
          return &plan;
      return nullptr;
    };
    auto objectPathsEqual = [](ArrayRef<RandomObjectPathElement> lhs,
                               ArrayRef<RandomObjectPathElement> rhs) {
      return lhs.size() == rhs.size() &&
             llvm::equal(lhs, rhs,
                         [](const RandomObjectPathElement &left,
                            const RandomObjectPathElement &right) {
                           return left.field == right.field &&
                                  left.concreteType == right.concreteType &&
                                  left.storageType == right.storageType;
                         });
    };

    // IEEE 1800-2023 18.5.7.1 solves the size of a random dynamic array or
    // queue before the constraints on its elements. Those constraints
    // instead read a fixed shadow of its leading elements, solved after the
    // size and sized by the constant bound of an always-active hard size
    // constraint, so the solver keeps a fixed set of variables.
    llvm::DenseMap<unsigned, unsigned> containerElementIndices;
    llvm::DenseSet<unsigned> diagnosedContainers;
    llvm::DenseSet<StringAttr> shadowedContainers;
    llvm::DenseMap<Operation *, RandomContainerShadow> containerShadows;
    auto referencedConstant =
        [&](Operation *value) -> std::optional<StringRef> {
      auto reference = value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (symbol == semanticSymbols.end() ||
          !isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
               semantic::SVSpecparamSymbolOp>(symbol->second))
        return std::nullopt;
      auto constant =
          symbol->second->getAttrOfType<StringAttr>("constant_value");
      return constant ? std::optional<StringRef>(constant.getValue())
                      : std::nullopt;
    };
    auto evaluateConstant = [&](Operation *expression) {
      return evaluateRandomConstantOperand(expression, referencedConstant);
    };
    std::function<Operation *(Operation *, SmallVectorImpl<int64_t> &,
                              Operation *&)>
        getStructureStoragePath = [&](Operation *expression,
                                      SmallVectorImpl<int64_t> &path,
                                      Operation *&container) -> Operation * {
      if (isa<semantic::SVMemberAccessExpressionOp>(expression)) {
        auto operands = getChildren(expression);
        auto sourceType =
            operands.size() == 1
                ? operands.front()->getAttrOfType<TypeAttr>("semantic_type")
                : TypeAttr{};
        auto structure =
            sourceType
                ? dyn_cast<semantic::SourceAggregateType>(sourceType.getValue())
                : semantic::SourceAggregateType{};
        if (structure && !structure.getIsPacked() && !structure.getIsUnion()) {
          auto ordinal =
              expression->getAttrOfType<IntegerAttr>("field_ordinal");
          if (!ordinal || ordinal.getValue().isNegative() ||
              ordinal.getValue().getActiveBits() > 31)
            return nullptr;
          Operation *source =
              getStructureStoragePath(operands.front(), path, container);
          if (!source)
            return nullptr;
          path.push_back(ordinal.getInt());
          return source;
        }
      }
      auto reference =
          expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (symbol == semanticSymbols.end() ||
          !isa<semantic::SVClassPropertySymbolOp>(symbol->second))
        return nullptr;
      container = expression;
      return symbol->second;
    };
    llvm::DenseMap<Type, unsigned> classContainersByElementType;
    for (const auto &container : containerProperties)
      if (container.classElement)
        ++classContainersByElementType[container.elementType];
    auto extractRuntimeElementPlan =
        [&](SmallVector<RandomContainerProperty>::iterator container,
            ArrayRef<Operation *> references,
            std::optional<unsigned> sizeProperty = std::nullopt) -> bool {
      // A dynamic array without a size constraint and an associative array
      // both keep their current indices. When each body reads only its own
      // candidate, the per-element solution sets are independent.
      // 18.4 and 18.5.8 (lrm-2023.txt:34423–34426,35141–35157).
      if (container->inertClassHandles || container->nestedObjectField ||
          !container->field)
        return false;
      Operation *source = container->source;
      auto sourceType = source->getAttrOfType<TypeAttr>("semantic_type");
      Type element =
          sourceType ? TypeSwitch<Type, Type>(sourceType.getValue())
                           .Case<semantic::DynArrayType, semantic::QueueType,
                                 semantic::AssocArrayType>([](auto array) {
                             return array.getElementType();
                           })
                           .Default(Type{})
                     : Type{};
      auto classElement = container->classElement;
      if (classElement) {
        // These entries form independent object solves. Another rand object
        // path could alias one of the entries and requires a joint plan.
        if (!nestedObjectPlans.empty() ||
            classContainersByElementType.lookup(container->elementType) > 1)
          return false;
        element = classElement->source.getSemanticType().value_or(Type{});
      }
      if (!element)
        return false;
      auto lookupSymbol = [&](Operation *node) -> Operation * {
        auto symbol = node->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        return symbol ? semanticSymbols.lookup(symbol.getLeafReference())
                      : nullptr;
      };
      llvm::SetVector<Operation *> loops;
      for (Operation *reference : references) {
        auto loop =
            reference->getParentOfType<semantic::SVForeachConstraintOp>();
        if (!loop || !llvm::is_contained(constraintRoots, loop->getParentOp()))
          return false;
        loops.insert(loop);
      }
      struct ElementConstraint {
        Operation *loop;
        Operation *body;
        DictionaryAttr dimension;
        SmallVector<Operation *> elementReads;
      };
      SmallVector<ElementConstraint> constraints;
      bool hasDefinition = false;
      for (Operation *operation : loops) {
        auto loop = cast<semantic::SVForeachConstraintOp>(operation);
        auto dimensions = loop.getLoopDimensions();
        auto parts = getChildren(loop);
        if (parts.size() != 2 || lookupSymbol(parts.front()) != source ||
            dimensions.size() != 1)
          return false;
        auto dimension = dyn_cast<DictionaryAttr>(dimensions[0]);
        auto iterator = dimension ? dimension.getAs<SymbolRefAttr>(
                                        foreach_metadata::iteratorSymbol)
                                  : SymbolRefAttr{};
        if (!iterator ||
            !dimension.getAs<StringAttr>(foreach_metadata::iteratorPath) ||
            !dimension.getAs<TypeAttr>(foreach_metadata::iteratorType))
          return false;
        ElementConstraint constraint{loop, parts.back(), dimension, {}};
        auto proveIndependence = [&](Operation *node) -> WalkResult {
          if (isa<semantic::SVForeachConstraintOp,
                  semantic::SVDisableSoftConstraintOp,
                  semantic::SVSolveBeforeConstraintOp>(node))
            return WalkResult::interrupt();
          if (auto call = dyn_cast<semantic::SVCallExpressionOp>(node);
              call && !call.getIsSystemCall())
            return WalkResult::interrupt();
          Operation *referenced = lookupSymbol(node);
          if (!referenced)
            return WalkResult::advance();
          if (referenced != source) {
            if (classElement && referenced == classElement->source &&
                llvm::is_contained(constraint.elementReads, node))
              return WalkResult::advance();
            auto property =
                dyn_cast<semantic::SVClassPropertySymbolOp>(referenced);
            return randomIndices.contains(referenced) ||
                           (property && property.getRandMode() !=
                                            semantic::SVRandMode::None)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          }
          Operation *select = node->getParentOp();
          if (!isa<semantic::SVElementSelectExpressionOp>(select))
            return WalkResult::interrupt();
          auto operands = getChildren(select);
          if (operands.size() != 2 || operands.front() != node ||
              peelValuePreservingConversions(operands.back())
                      ->getAttrOfType<SymbolRefAttr>("referenced_symbol") !=
                  iterator)
            return WalkResult::interrupt();
          if (classElement) {
            Operation *member = select->getParentOp();
            auto access =
                dyn_cast<semantic::SVMemberAccessExpressionOp>(member);
            if (!access || lookupSymbol(access) != classElement->source ||
                getChildren(access).front() != select)
              return WalkResult::interrupt();
            constraint.elementReads.push_back(member);
          } else {
            constraint.elementReads.push_back(select);
          }
          return WalkResult::advance();
        };
        if (constraint.body->walk(proveIndependence).wasInterrupted())
          return false;
        if (classElement) {
          auto block = sim::get<sim::metadata::RandomConstraintBlock>(
              loop->getParentOp());
          bool active =
              !block || isConstraintModeFixed(constraintGroups[block.getInt()]);
          SmallVector<Operation *> items =
              isa<semantic::SVConstraintListOp>(constraint.body)
                  ? getChildren(constraint.body)
                  : SmallVector<Operation *>{constraint.body};
          for (Operation *item : items) {
            auto expression =
                dyn_cast<semantic::SVExpressionConstraintOp>(item);
            auto children = getChildren(item);
            auto equal =
                expression && !expression.getIsSoft() && children.size() == 1
                    ? dyn_cast<semantic::SVBinaryExpressionOp>(children.front())
                    : semantic::SVBinaryExpressionOp{};
            if (!active || !equal ||
                equal.getOperatorKind() != semantic::SVBinaryOperator::Equality)
              continue;
            auto operands = getChildren(equal);
            if (operands.size() != 2)
              continue;
            for (unsigned side : {0u, 1u}) {
              Operation *field = peelValuePreservingConversions(operands[side]);
              Operation *state = operands[1 - side];
              if (llvm::is_contained(constraint.elementReads, field) &&
                  llvm::none_of(constraint.elementReads, [&](Operation *read) {
                    return state->isAncestor(read);
                  }))
                hasDefinition = true;
            }
          }
        }
        constraints.push_back(std::move(constraint));
      }
      // Repeated handles are one random object (18.4 and 18.5.8,
      // lrm-2023.txt:34411–34429,35257–35261). If the parent's foreach
      // mentions such a field, its value must have one unconditional
      // definition per index. Conflicting definitions can then be rejected
      // before any alias is published, without selecting a candidate that
      // might have another value in their intersection.
      if (classElement && !constraints.empty() && !hasDefinition)
        return false;

      SmallVector<RandomSubdomain> domains;
      Location location = getSemanticLocation(source);
      if (failed(collectRandomSubdomains(element, 0, domains, location)))
        return false;
      Type valueType =
          classElement ? classElement->type : container->elementType;
      auto width = getRandomPropertyWidth(valueType);
      if (!width)
        return false;
      Operation *plan = call->cloneWithoutRegions();
      auto &body = plan->getRegion(0).emplaceBlock();
      SmallVector<Attribute> dimensions;
      for (const ElementConstraint &constraint : constraints) {
        Operation *root = constraint.loop->getParentOp();
        Operation *rowRoot = root->cloneWithoutRegions();
        auto &row = rowRoot->getRegion(0).emplaceBlock();
        rowRoot->setAttr("item_count", builder.getI64IntegerAttr(1));
        for (Operation *select : constraint.elementReads) {
          OperationState state(
              select->getLoc(),
              semantic::SVNamedValueExpressionOp::getOperationName());
          state.addAttribute("node_id", select->getAttr("node_id"));
          state.addAttribute("semantic_type", select->getAttr("semantic_type"));
          Operation *reference =
              classElement ? select : getChildren(select).front();
          state.addAttribute("referenced_symbol",
                             reference->getAttr("referenced_symbol"));
          state.addAttribute("referenced_path",
                             builder.getStringAttr(getHierarchyName(source)));
          state.addAttribute(
              "is_signed", builder.getBoolAttr(isSignedSemanticType(element)));
          state.addRegion()->emplaceBlock();
          Operation *candidate = OpBuilder(select).create(state);
          sim::set<sim::metadata::RandomVariable>(candidate,
                                                  builder.getI32IntegerAttr(0));
          select->erase();
        }
        constraint.body->walk([&](Operation *node) {
          Operation *referenced = lookupSymbol(node);
          if (isa_and_nonnull<semantic::SVParameterSymbolOp,
                              semantic::SVEnumValueSymbolOp,
                              semantic::SVSpecparamSymbolOp>(referenced))
            copyConstantSymbolValue(node, referenced);
          auto property =
              dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(referenced);
          if (property &&
              property.getLifetime() != semantic::SVVariableLifetime::Static)
            if (auto field = classFieldSymbols.lookup(referenced))
              sim::set<sim::metadata::ClassField>(node, field);
        });
        constraint.body->moveBefore(&row, row.end());
        body.push_back(rowRoot);
        dimensions.push_back(constraint.dimension);
        constraint.loop->erase();
        root->setAttr("item_count",
                      builder.getI64IntegerAttr(getChildren(root).size()));
      }
      plan->setAttr("argument_count", builder.getI64IntegerAttr(0));
      plan->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({}));
      plan->setAttr("has_this_class", builder.getBoolAttr(false));
      plan->setAttr("has_inline_constraints",
                    builder.getBoolAttr(!constraints.empty()));
      sim::mark<sim::metadata::Randomize>(plan);
      sim::mark<sim::metadata::RandomizeScope>(plan);
      if (classElement)
        sim::set<sim::metadata::RandomClassElementPlan>(
            plan, sim::RandomClassElementPlanAttr::get(
                      context, container->field, container->type,
                      container->modeIndex,
                      classFieldSymbols.lookup(classElement->source), valueType,
                      classElement->modeIndex, hasDefinition));
      else
        sim::set<sim::metadata::RandomElementPlanContainer>(
            plan, sim::RandomContainerAttr::get(
                      context, container->field, container->type,
                      container->elementType, container->elementWidth,
                      container->modeIndex, false, {}));
      sim::set<sim::metadata::RandomElementPlanDimensions>(
          plan, builder.getArrayAttr(dimensions));
      if (sizeProperty)
        sim::set<sim::metadata::RandomElementPlanSize>(
            plan, builder.getI32IntegerAttr(*sizeProperty));
      auto target = sim::RandomPropertyAttr::get(
          context, {}, builder.getStringAttr(getHierarchyName(source)), {},
          valueType, *width, 0, isSignedSemanticType(element), false,
          std::nullopt, {}, {}, {}, {}, std::nullopt, std::nullopt, {},
          randomDomains(domains), {});
      auto empty = builder.getArrayAttr({});
      sim::set<sim::metadata::RandomProperties>(plan,
                                                builder.getArrayAttr({target}));
      sim::set<sim::metadata::RandomContainerProperties>(plan, empty);
      sim::set<sim::metadata::RandomNestedConstraintModes>(plan, empty);
      sim::set<sim::metadata::RandomNestedHooks>(plan, empty);
      sim::set<sim::metadata::RandomRecursiveAliasGuards>(plan, empty);
      sim::set<sim::metadata::RandomTotalWidth>(
          plan, builder.getI64IntegerAttr(*width));
      sim::set<sim::metadata::RandomConstraintCount>(
          plan, builder.getI32IntegerAttr(constraintGroups.size()));
      call->getRegion(0).front().push_back(plan);
      containerProperties.erase(container);
      return true;
    };
    for (unsigned sizeIndex = 0, sizeCount = properties.size();
         sizeIndex != sizeCount; ++sizeIndex) {
      if (!properties[sizeIndex].isContainerSize ||
          !isa<sim::DynamicArrayType, sim::QueueType>(
              properties[sizeIndex].containerType))
        continue;
      RandomProperty size = properties[sizeIndex];
      auto symbol = size.source->getAttrOfType<StringAttr>(
          SymbolTable::getSymbolAttrName());
      auto ownsRoot = [&](Operation *root) {
        NestedObjectPlan *owner = getNestedConstraintOwner(root);
        return owner ? owner->field == size.nestedObjectField &&
                           objectPathsEqual(owner->nestedObjectPath,
                                            size.nestedObjectPath)
                     : !size.nestedObjectField;
      };
      auto matchesContainerReference = [&](Operation *operand) {
        if (size.storagePath) {
          SmallVector<int64_t> path;
          Operation *base = nullptr;
          return getStructureStoragePath(operand, path, base) == size.source &&
                 llvm::equal(path, size.storagePath.asArrayRef());
        }
        auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(operand);
        auto reference =
            named ? named->getAttrOfType<SymbolRefAttr>("referenced_symbol")
                  : SymbolRefAttr{};
        return reference && reference.getLeafReference() == symbol;
      };
      auto isSizeCall = [&](Operation *expression) {
        auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(expression);
        if (!call || !call.getIsSystemCall() || call.getCalleeName() != "size")
          return false;
        auto operands = getChildren(call);
        return operands.size() == 1 &&
               matchesContainerReference(operands.front());
      };
      SmallVector<Operation *> elementReferences;
      SmallVector<Operation *> activeRoots;
      Operation *sizeCall = nullptr;
      bool softSize = false;
      bool unsupported = false;
      for (Operation *root : constraintRoots) {
        if (!ownsRoot(root))
          continue;
        root->walk([&](Operation *reference) {
          if (!matchesContainerReference(reference))
            return;
          Operation *parent = reference->getParentOp();
          if (isSizeCall(parent)) {
            if (!sizeCall)
              sizeCall = parent;
            if (auto expression =
                    parent
                        ->getParentOfType<semantic::SVExpressionConstraintOp>())
              softSize |= expression.getIsSoft();
            if (size.storagePath) {
              auto block = sim::get<sim::metadata::RandomConstraintBlock>(root);
              if (block && block.getValue().getActiveBits() <= 6)
                size.sizeConstraintMask |= uint64_t{1}
                                           << block.getValue().getZExtValue();
              else if (!block)
                size.hasUnconditionalSizeConstraint = true;
            }
            return;
          }
          auto reduction = dyn_cast<semantic::SVCallExpressionOp>(parent);
          bool isReduction =
              reduction && reduction.getIsSystemCall() &&
              isRandomArrayReductionMethod(reduction.getCalleeName()) &&
              getChildren(parent).back() == reference;
          if (!isReduction &&
              !isa<semantic::SVUniquenessConstraintOp>(parent) &&
              (!isa<semantic::SVElementSelectExpressionOp,
                    semantic::SVForeachConstraintOp>(parent) ||
               getChildren(parent).front() != reference)) {
            emitError(getSemanticLocation(reference))
                << "constraints read a random dynamic array or queue only "
                   "through size(), element selects, foreach, array reduction "
                   "methods, and unique";
            unsupported = true;
            return;
          }
          elementReferences.push_back(reference);
        });
        auto block = sim::get<sim::metadata::RandomConstraintBlock>(root);
        if (!block ||
            (block.getValue().getActiveBits() <= 32 &&
             block.getValue().getZExtValue() < constraintGroups.size() &&
             isConstraintModeFixed(
                 constraintGroups[block.getValue().getZExtValue()])))
          activeRoots.push_back(root);
      }
      if (unsupported) {
        diagnosedContainers.insert(sizeIndex);
        invalid = true;
        continue;
      }
      // A member without size or element constraints keeps its existing
      // extent. Lowering randomizes those elements through its member path.
      if (elementReferences.empty() && (!size.storagePath || !sizeCall))
        continue;
      if (!sizeCall && !size.storagePath && !size.nestedObjectField) {
        auto container =
            llvm::find_if(containerProperties, [&](const auto &entry) {
              return entry.source == size.source && !entry.nestedObjectField;
            });
        if (container != containerProperties.end() &&
            extractRuntimeElementPlan(container, elementReferences)) {
          properties[sizeIndex].sizeConstraintMask = 0;
          properties[sizeIndex].hasUnconditionalSizeConstraint = false;
          continue;
        }
      }
      Location location = getSemanticLocation(
          elementReferences.empty() ? size.source : elementReferences.front());
      // size() is never negative, so it keeps its value through any
      // conversion at least as wide.
      auto isSizeOperand = [&](Operation *operand) {
        return isSizeCall(
            peelValuePreservingConversions(operand, /*nonnegative=*/true));
      };
      auto bound =
          getBoundedRandomSize(activeRoots, isSizeOperand, referencedConstant);
      if (!bound && sizeCall && softSize && !size.storagePath &&
          !size.nestedObjectField) {
        auto container =
            llvm::find_if(containerProperties, [&](const auto &entry) {
              return entry.source == size.source && !entry.nestedObjectField &&
                     !entry.classElement;
            });
        if (container != containerProperties.end() &&
            extractRuntimeElementPlan(container, elementReferences, sizeIndex))
          continue;
      }
      if (!bound || !sizeCall) {
        emitError(location)
            << "constraints on the elements of a random dynamic array or "
               "queue require an always-active hard constraint that bounds "
               "its size() by a constant";
        diagnosedContainers.insert(sizeIndex);
        invalid = true;
        continue;
      }
      if (*bound > maxRandomContainerShadowElements) {
        emitError(location)
            << "the size() bound " << llvm::toString(*bound, 10)
            << " of a random dynamic array or queue with constrained "
               "elements exceeds the "
            << maxRandomContainerShadowElements
            << " elements an executable randomization plan supports";
        diagnosedContainers.insert(sizeIndex);
        invalid = true;
        continue;
      }
      // A container that cannot hold an element still needs a nonempty
      // shadow; every read of it is invalid.
      uint64_t count =
          bound->isStrictlyPositive() ? bound->getZExtValue() : uint64_t{1};
      TypeAttr referenceType =
          elementReferences.empty()
              ? TypeAttr{}
              : elementReferences.front()->getAttrOfType<TypeAttr>(
                    "semantic_type");
      Type semanticContainer = size.storagePath
                                   ? size.structMember.getSemanticType()
                               : referenceType ? referenceType.getValue()
                                               : Type{};
      Type semanticElement =
          semanticContainer
              ? TypeSwitch<Type, Type>(semanticContainer)
                    .Case<semantic::DynArrayType, semantic::QueueType>(
                        [](auto container) {
                          return container.getElementType();
                        })
                    .Default(Type{})
              : Type{};
      if (!semanticElement) {
        emitError(location) << "random container reference has no element type";
        diagnosedContainers.insert(sizeIndex);
        invalid = true;
        continue;
      }
      auto shadowType = TypeAttr::get(semantic::RangedUnpackedArrayType::get(
          context, semanticElement, 0, static_cast<int64_t>(count) - 1));
      for (Operation *reference : elementReferences) {
        reference->setAttr("semantic_type", shadowType);
        containerShadows[reference] = {count, sizeCall};
        if (auto referenced =
                reference->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
          shadowedContainers.insert(referenced.getLeafReference());
      }
      shadowedContainers.insert(symbol);
      FailureOr<Type> type =
          elementReferences.empty()
              ? normalizeSemanticType(shadowType.getValue(), location,
                                      size.source)
              : getNormalizedSemanticType(elementReferences.front());
      auto array = succeeded(type) ? dyn_cast<sim::UnpackedArrayType>(*type)
                                   : sim::UnpackedArrayType{};
      std::optional<unsigned> width =
          array ? getRandomPropertyWidth(array) : std::nullopt;
      SmallVector<RandomSubdomain> domains;
      if (!array || !width ||
          array.getElementType() !=
              randomContainerElementType(size.containerType) ||
          failed(collectRandomSubdomains(shadowType.getValue(), 0, domains,
                                         location))) {
        emitError(location)
            << "the elements of a random dynamic array or queue have no "
               "fixed integral representation";
        diagnosedContainers.insert(sizeIndex);
        invalid = true;
        continue;
      }
      properties[sizeIndex].sizeConstraintMask = size.sizeConstraintMask;
      properties[sizeIndex].hasUnconditionalSizeConstraint =
          size.hasUnconditionalSizeConstraint;
      RandomProperty elements = std::move(size);
      elements.type = array;
      elements.width = *width;
      elements.isContainerSize = false;
      elements.sizeConstraintMask = 0;
      elements.hasUnconditionalSizeConstraint = false;
      elements.isSigned = isSignedSemanticType(shadowType.getValue());
      elements.domains = std::move(domains);
      elements.containerElementsOf = sizeIndex;
      containerElementIndices[sizeIndex] = properties.size();
      // The shadow writes every element the size keeps.
      llvm::erase_if(
          containerProperties, [&](const RandomContainerProperty &container) {
            return container.source == elements.source &&
                   container.nestedObjectField == elements.nestedObjectField &&
                   objectPathsEqual(container.nestedObjectPath,
                                    elements.nestedObjectPath);
          });
      properties.push_back(std::move(elements));
    }
    for (size_t index = 0; index < containerProperties.size();) {
      auto container = containerProperties.begin() + index;
      if (isa<sim::AssocArrayType>(container->type) ||
          container->classElement) {
        StringAttr symbol = SymbolTable::getSymbolName(container->source);
        SmallVector<Operation *> references;
        for (Operation *root : constraintRoots)
          root->walk([&](Operation *node) {
            auto reference =
                node->getAttrOfType<SymbolRefAttr>("referenced_symbol");
            if (reference && reference.getLeafReference() == symbol)
              references.push_back(node);
          });
        if (!references.empty() || container->classElement) {
          if (extractRuntimeElementPlan(container, references))
            continue;
          if (container->classElement)
            emitError(getSemanticLocation(container->source))
                << "class container constraints require independent primitive "
                   "fields with unconditional foreach definitions";
          else
            emitError(getSemanticLocation(container->source))
                << "constraints over a random associative array are not "
                   "executable yet outside independent foreach bodies";
          invalid = true;
        }
      }
      ++index;
    }
    if (!containerShadows.empty()) {
      if (failed(expandShadowedRandomArrayReductions(
              constraintRoots, containerShadows, builder))) {
        invalid = true;
        return true;
      }
      for (Operation *&root : constraintRoots)
        if (failed(guardRandomContainerElements(root, containerShadows,
                                                builder))) {
          invalid = true;
          return true;
        }
    }
    // A reference to a container with a shadow reads the shadow, except as
    // the operand of size().
    auto resolveContainerElements =
        [&](Operation *reference,
            std::optional<unsigned> index) -> std::optional<unsigned> {
      if (!index)
        return index;
      auto elements = containerElementIndices.find(*index);
      auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(
          reference->getParentOp());
      if (elements == containerElementIndices.end() ||
          (call && call.getIsSystemCall() && call.getCalleeName() == "size"))
        return index;
      return elements->second;
    };

    if (failed(
            expandStaticRandomForeachConstraints(constraintRoots, builder)) ||
        failed(expandStaticRandomArrayReductions(constraintRoots, builder)) ||
        failed(expandStaticRandomUniquenessConstraints(constraintRoots,
                                                       builder))) {
      invalid = true;
      return true;
    }
    if (!containerShadows.empty())
      replaceInvalidRandomContainerReads(
          constraintRoots,
          [&](Operation *reference) {
            auto referenced =
                reference->getAttrOfType<SymbolRefAttr>("referenced_symbol");
            auto type = reference->getAttrOfType<TypeAttr>("semantic_type");
            return isa<semantic::SVNamedValueExpressionOp,
                       semantic::SVMemberAccessExpressionOp>(reference) &&
                   referenced && type &&
                   isa<semantic::RangedUnpackedArrayType>(type.getValue()) &&
                   shadowedContainers.contains(referenced.getLeafReference());
          },
          evaluateConstant, builder);
    NestedObjectPlan *randomValueOwner = nullptr;
    auto getObjectFieldPath = [&](FlatSymbolRefAttr field,
                                  ArrayRef<RandomObjectPathElement> path) {
      SmallVector<Attribute> fields;
      if (field)
        fields.push_back(field);
      for (const RandomObjectPathElement &element : path)
        fields.push_back(element.field);
      return builder.getArrayAttr(fields);
    };
    ArrayAttr rootObjectPath = builder.getArrayAttr({});
    llvm::DenseMap<NestedObjectPlan *, ArrayAttr> randomOwnerPaths;
    for (NestedObjectPlan &plan : nestedObjectPlans)
      randomOwnerPaths[&plan] =
          getObjectFieldPath(plan.field, plan.nestedObjectPath);
    llvm::DenseMap<std::pair<Operation *, ArrayAttr>, unsigned>
        randomValueIndices;
    llvm::SmallPtrSet<Operation *, 16> nestedRandomSources;
    for (auto [index, property] : llvm::enumerate(properties)) {
      if (!property.storagePath && !property.containerElementsOf)
        randomValueIndices[{property.source,
                            getObjectFieldPath(property.nestedObjectField,
                                               property.nestedObjectPath)}] =
            index;
      if (property.nestedObjectField)
        nestedRandomSources.insert(property.source);
    }
    auto getRandomPropertyIndex =
        [&](Operation *source) -> std::optional<unsigned> {
      auto found = randomValueIndices.find(
          {source, randomValueOwner ? randomOwnerPaths.lookup(randomValueOwner)
                                    : rootObjectPath});
      return found != randomValueIndices.end()
                 ? std::optional<unsigned>(found->second)
                 : std::nullopt;
    };
    // A global member reference selects a leaf by its receiver path, not by
    // the shared declaration of that leaf. Runtime object-identity equations
    // still unify aliases. Keep the receiver expression intact so creation
    // validity evaluates each null dereference under the normal guard algebra.
    auto getMemberSourceAndOwner = [&](Operation *expression)
        -> std::optional<std::pair<Operation *, ArrayAttr>> {
      if (!isa<semantic::SVMemberAccessExpressionOp>(expression))
        return std::nullopt;
      auto operands = getChildren(expression);
      auto receiverType =
          operands.size() == 1
              ? operands.front()->getAttrOfType<TypeAttr>("semantic_type")
              : TypeAttr{};
      if (!receiverType ||
          !isa<semantic::ClassHandleType>(receiverType.getValue()))
        return std::nullopt;
      auto leafReference =
          expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto leaf = leafReference
                      ? semanticSymbols.find(leafReference.getLeafReference())
                      : semanticSymbols.end();
      if (leaf == semanticSymbols.end())
        return std::nullopt;
      SmallVector<Attribute> reversedFields;
      Operation *address = operands.front();
      Operation *rootSource = nullptr;
      bool rootReceiver = false;
      while (address) {
        auto reference =
            address->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto symbol = reference
                          ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
        if (symbol == semanticSymbols.end())
          return std::nullopt;
        // Inline constraints can spell the randomized receiver explicitly,
        // including a class-handle formal. It is the root occurrence even
        // though its declaration is outside the receiver's class hierarchy.
        if (isa<semantic::SVNamedValueExpressionOp>(address) &&
            isa<semantic::SVNamedValueExpressionOp>(
                callChildren[receiverIndex]) &&
            reference ==
                callChildren[receiverIndex]->getAttrOfType<SymbolRefAttr>(
                    "referenced_symbol") &&
            !(randomValueOwner &&
              symbol->second->getAttrOfType<StringAttr>("name") ==
                  builder.getStringAttr("this"))) {
          rootReceiver = true;
          break;
        }
        auto property =
            dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
        if (!property) {
          auto name = symbol->second->getAttrOfType<StringAttr>("name");
          if (!name || name.getValue() != "this" ||
              !isa<semantic::SVVariableSymbolOp>(symbol->second))
            return std::nullopt;
          rootSource = symbol->second;
          break;
        }
        if (property.getLifetime() == semantic::SVVariableLifetime::Static)
          return std::nullopt;
        FlatSymbolRefAttr field = classFieldSymbols.lookup(property);
        if (!field)
          return std::nullopt;
        reversedFields.push_back(field);
        rootSource = property;
        if (!isa<semantic::SVMemberAccessExpressionOp>(address))
          break;
        auto parents = getChildren(address);
        if (parents.size() != 1)
          return std::nullopt;
        address = parents.front();
      }
      SmallVector<Attribute> fields;
      if (!rootReceiver && randomValueOwner &&
          llvm::is_contained(randomValueOwner->hierarchy,
                             getOwningClass(rootSource)))
        llvm::append_range(fields, randomOwnerPaths.lookup(randomValueOwner));
      else if (!rootReceiver &&
               !llvm::is_contained(hierarchy, getOwningClass(rootSource)))
        return std::nullopt;
      llvm::append_range(fields, llvm::reverse(reversedFields));
      return std::make_pair(leaf->second, builder.getArrayAttr(fields));
    };
    auto getNestedMemberIndex =
        [&](Operation *expression) -> std::optional<unsigned> {
      auto member = getMemberSourceAndOwner(expression);
      if (!member)
        return std::nullopt;
      auto found = randomValueIndices.find(*member);
      return found != randomValueIndices.end()
                 ? std::optional<unsigned>(found->second)
                 : std::nullopt;
    };

    SmallVector<uint64_t> randomPropertyWidths;
    for (const RandomProperty &property : properties)
      randomPropertyWidths.push_back(property.width);
    // An unpacked structure contributes the leaves explicitly declared rand
    // or randc, rather than one packed solver variable for the entire value.
    // Ordinary members, including nonintegral members, remain state values.
    llvm::DenseMap<std::tuple<Operation *, ArrayAttr, Attribute>, unsigned>
        structureValueIndices;
    llvm::DenseMap<std::pair<Operation *, Attribute>, unsigned>
        staticStructureValueIndices;
    for (auto [index, property] : llvm::enumerate(properties))
      if (property.storagePath && !property.containerElementsOf) {
        structureValueIndices[{property.source,
                               getObjectFieldPath(property.nestedObjectField,
                                                  property.nestedObjectPath),
                               property.storagePath}] = index;
        if (auto source =
                dyn_cast<semantic::SVClassPropertySymbolOp>(property.source);
            source && source.getLifetime() ==
                          semantic::SVVariableLifetime::Static)
          staticStructureValueIndices.try_emplace(
              std::make_pair(property.source, Attribute(property.storagePath)),
              index);
      }
    auto getStructureMemberIndex =
        [&](Operation *expression) -> std::optional<unsigned> {
      SmallVector<int64_t> path;
      Operation *container = nullptr;
      Operation *source = getStructureStoragePath(expression, path, container);
      if (!source || path.empty())
        return std::nullopt;
      Attribute storage = builder.getDenseI64ArrayAttr(path);
      if (auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(source);
          property && property.getLifetime() ==
                          semantic::SVVariableLifetime::Static) {
        auto found = staticStructureValueIndices.find({source, storage});
        return found != staticStructureValueIndices.end()
                   ? resolveContainerElements(expression, found->second)
                   : std::nullopt;
      }
      ArrayAttr owner = randomValueOwner
                            ? randomOwnerPaths.lookup(randomValueOwner)
                            : rootObjectPath;
      if (isa<semantic::SVMemberAccessExpressionOp>(container)) {
        auto member = getMemberSourceAndOwner(container);
        if (!member || member->first != source)
          return std::nullopt;
        owner = member->second;
      }
      auto found = structureValueIndices.find({source, owner, storage});
      return found != structureValueIndices.end()
                 ? resolveContainerElements(expression, found->second)
                 : std::nullopt;
    };
    auto getRandomValuePath = [&](Operation *expression)
        -> FailureOr<std::optional<RandomConstraintPath>> {
      return talos::simlowering::getRandomConstraintPath(
          expression, randomPropertyWidths,
          [&](Operation *value) -> std::optional<unsigned> {
            if (auto index = getNestedMemberIndex(value))
              return index;
            if (auto index = getStructureMemberIndex(value))
              return index;
            auto reference =
                value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
            auto symbol =
                reference ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
            if (symbol != semanticSymbols.end() &&
                isa<semantic::SVMemberAccessExpressionOp>(value) &&
                isa<semantic::SVClassPropertySymbolOp>(symbol->second))
              return std::nullopt;
            return symbol == semanticSymbols.end()
                       ? std::nullopt
                       : resolveContainerElements(
                             value, getRandomPropertyIndex(symbol->second));
          });
    };

    for (Operation *root : constraintRoots) {
      randomValueOwner = getNestedConstraintOwner(root);
      if (randomValueOwner)
        continue;
      root->walk([&](Operation *expression) {
        auto reference =
            expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto source = reference
                          ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
        if (source == semanticSymbols.end() ||
            !nestedRandomSources.contains(source->second) ||
            getNestedMemberIndex(expression) ||
            (!isa<semantic::SVMemberAccessExpressionOp>(expression) &&
             getRandomPropertyIndex(source->second)))
          return;
        emitError(getSemanticLocation(expression))
            << "global random object constraint requires a statically "
               "resolved active-object path";
        invalid = true;
      });
    }
    randomValueOwner = nullptr;

    SmallVector<uint64_t> randomPropertyOffsets;
    uint64_t randomPropertyOffset = 0;
    for (const RandomProperty &property : properties) {
      randomPropertyOffsets.push_back(randomPropertyOffset);
      randomPropertyOffset += property.width;
    }
    bool hasPriorityCalls = false;
    for (Operation *root : constraintRoots)
      root->walk([&](semantic::SVCallExpressionOp call) {
        hasPriorityCalls |= !call.getIsSystemCall();
      });
    for (Operation *root : constraintRoots) {
      randomValueOwner = getNestedConstraintOwner(root);
      if (failed(freezeRandomConstraintPriorityInputs(
              root, randomPropertyOffsets, randomPropertyOffset, builder,
              getRandomValuePath,
              [&](Type type, unsigned ordinal) {
                return getRandomStructureField(type, ordinal);
              },
              hasPriorityCalls))) {
        invalid = true;
        return true;
      }
    }
    randomValueOwner = nullptr;

    auto resolveConstraintFunction = [&](semantic::SVCallExpressionOp function)
        -> FailureOr<RandomConstraintCallTarget> {
      if (function.getIsSystemCall()) {
        emitError(getSemanticLocation(function))
            << "system function calls in constraints are not executable yet";
        return failure();
      }
      auto reference =
          function->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      auto target =
          symbol == semanticSymbols.end()
              ? semantic::SVSubroutineSymbolOp{}
              : dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second);
      if (!target) {
        emitError(getSemanticLocation(function))
            << "constraint function does not resolve to a subroutine";
        return failure();
      }
      if (target.getSubroutineKind() != semantic::SVSubroutineKind::Function ||
          target.getIsConstructor().value_or(false) ||
          target.getIsBuiltin().value_or(false) ||
          target.getIsDpiImport().value_or(false)) {
        emitError(getSemanticLocation(function))
            << "constraint calls require a user-defined SystemVerilog "
               "function";
        return failure();
      }

      semantic::SVClassTypeOp owner = getOwningClass(target);
      bool instanceMethod = owner && !target.getIsStatic().value_or(false);
      SmallVector<Operation *> callChildren = getChildren(function);
      uint64_t argumentCount = function.getArgumentCount();
      if (argumentCount > callChildren.size()) {
        emitError(getSemanticLocation(function))
            << "constraint function has malformed argument metadata";
        return failure();
      }
      ArrayRef<Operation *> receiverChildren =
          ArrayRef(callChildren).drop_back(argumentCount);
      if (instanceMethod) {
        if (function.getHasThisClass()) {
          if (receiverChildren.size() != 1) {
            emitError(getSemanticLocation(function))
                << "constraint instance function has malformed receiver "
                   "metadata";
            return failure();
          }
          auto receiverRef =
              receiverChildren.front()->getAttrOfType<SymbolRefAttr>(
                  "referenced_symbol");
          auto receiver =
              receiverRef ? semanticSymbols.find(receiverRef.getLeafReference())
                          : semanticSymbols.end();
          auto variable =
              receiver == semanticSymbols.end()
                  ? semantic::SVVariableSymbolOp{}
                  : dyn_cast<semantic::SVVariableSymbolOp>(receiver->second);
          if (!variable || variable.getName().value_or("") != "this" ||
              !variable.getIsCompilerGenerated().value_or(false))
            return resolveConstraintHelperReceiver(function, target,
                                                   receiverChildren.front());
        } else if (!receiverChildren.empty()) {
          emitError(getSemanticLocation(function))
              << "constraint instance function has unexpected receiver "
                 "metadata";
          return failure();
        }
        if (!llvm::is_contained(hierarchy, owner)) {
          emitError(getSemanticLocation(function))
              << "constraint instance function has no compatible this";
          return failure();
        }
      } else if (!receiverChildren.empty()) {
        emitError(getSemanticLocation(function))
            << "constraint non-instance function has unexpected receiver "
               "metadata";
        return failure();
      }

      if (instanceMethod && target.getIsVirtual().value_or(false) &&
          !function.getIsSuperClass()) {
        auto slot = virtualMethodSlots.find(target);
        if (slot == virtualMethodSlots.end() || slot->second == UINT32_MAX) {
          emitError(getSemanticLocation(function))
              << "constraint virtual function has no executable dispatch "
                 "slot";
          return failure();
        }
        for (semantic::SVClassTypeOp classType : llvm::reverse(hierarchy)) {
          bool found = false;
          for (Operation *member : getChildren(classType)) {
            semantic::SVSubroutineSymbolOp candidate = getClassMethod(member);
            auto candidateSlot = virtualMethodSlots.find(candidate);
            if (candidate && candidateSlot != virtualMethodSlots.end() &&
                candidateSlot->second == slot->second) {
              target = candidate;
              found = true;
              break;
            }
          }
          if (found)
            break;
        }
      }
      return RandomConstraintCallTarget{target, {}};
    };

    auto isRandomContainerSizeCall = [&](semantic::SVCallExpressionOp call) {
      if (!call.getIsSystemCall() || call.getCalleeName() != "size")
        return false;
      SmallVector<Operation *> operands = getChildren(call);
      if (operands.size() != 1)
        return false;
      if (auto member = getStructureMemberIndex(operands.front()))
        return properties[*member].isContainerSize;
      auto reference =
          operands.front()->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      auto index = symbol == semanticSymbols.end()
                       ? randomIndices.end()
                       : randomIndices.find(symbol->second);
      return index != randomIndices.end() &&
             properties[index->second].isContainerSize;
    };
    if (failed(expandRandomConstraintFunctions(
            constraintRoots, semanticSymbols, builder, randomIndices,
            [&](semantic::SVCallExpressionOp expression) {
              // A reduction left unexpanded is over state the randomize call
              // does not write, which the plan captures as a value, along with
              // its with clause's item.index.
              return isRandomContainerSizeCall(expression) ||
                     (expression.getIsSystemCall() &&
                      (isRandomConstraintSystemFunction(
                           expression.getCalleeName()) ||
                       isRandomArrayReductionMethod(
                           expression.getCalleeName()) ||
                       expression.getCalleeName() == "index"));
            },
            resolveConstraintFunction))) {
      invalid = true;
      return true;
    }

    uint64_t totalWidth = 0;
    for (const RandomProperty &property : properties) {
      if (property.width > UINT32_MAX - totalWidth) {
        emitError(getSemanticLocation(call))
            << "the executable randomization plan exceeds its 32-bit bit "
               "offset space";
        invalid = true;
        return true;
      }
      totalWidth += property.width;
    }

    for (Operation *root : constraintRoots) {
      root->walk([&](Operation *nested) {
        if (isa<semantic::SVExpressionConstraintOp>(nested))
          return;
        if (auto solve =
                dyn_cast<semantic::SVSolveBeforeConstraintOp>(nested)) {
          auto solveCount = solve->getAttrOfType<IntegerAttr>("solve_count");
          auto afterCount = solve->getAttrOfType<IntegerAttr>("after_count");
          SmallVector<Operation *> operands = getChildren(solve);
          if (solveCount && afterCount && !solveCount.getValue().isNegative() &&
              !afterCount.getValue().isNegative() &&
              solveCount.getValue().getActiveBits() <= 64 &&
              afterCount.getValue().getActiveBits() <= 64) {
            uint64_t beforeSize = solveCount.getValue().getZExtValue();
            uint64_t afterSize = afterCount.getValue().getZExtValue();
            if (beforeSize <= operands.size() &&
                afterSize == operands.size() - beforeSize) {
              for (Operation *before :
                   ArrayRef(operands).take_front(beforeSize))
                for (Operation *after :
                     ArrayRef(operands).drop_front(beforeSize)) {
                  auto beforeSymbol =
                      before->getAttrOfType<SymbolRefAttr>("referenced_symbol");
                  auto afterSymbol =
                      after->getAttrOfType<SymbolRefAttr>("referenced_symbol");
                  if (beforeSymbol && beforeSymbol == afterSymbol) {
                    emitError(getSemanticLocation(solve))
                        << "solve before cannot order a property before itself";
                    invalid = true;
                    return;
                  }
                }
            }
          }
          return;
        }
        if (isa<semantic::SVConstraintListOp,
                semantic::SVImplicationConstraintOp,
                semantic::SVConditionalConstraintOp,
                semantic::SVUniquenessConstraintOp,
                semantic::SVDisableSoftConstraintOp,
                semantic::SVForeachConstraintOp>(nested))
          return;
        if (nested->hasTrait<OpTrait::SemanticDeclarativeNode>() &&
            !isa<semantic::SVExpressionConstraintOp>(nested)) {
          emitError(getSemanticLocation(nested))
              << "constraint form is outside the executable hard-expression "
                 "boundary: "
              << nested->getName();
          invalid = true;
          return;
        }
        auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
        if (nested->hasTrait<OpTrait::SemanticASTNode>() &&
            !isSupportedRandomConstraintExpression(nested) &&
            !(call && isRandomContainerSizeCall(call)) &&
            !(call && call.getIsSystemCall() &&
              (isRandomArrayReductionMethod(call.getCalleeName()) ||
               call.getCalleeName() == "index"))) {
          emitError(getSemanticLocation(nested))
              << "constraint expression is outside the total side-effect-free "
                 "executable boundary: "
              << nested->getName();
          invalid = true;
        }
      });
    }

    SmallVector<Attribute> propertyAttrs;
    for (const RandomProperty &property : properties) {
      sim::RandomContainerSizeAttr containerSize;
      if (property.isContainerSize)
        containerSize = sim::RandomContainerSizeAttr::get(
            context, property.containerType, property.sizeConstraintMask,
            property.hasUnconditionalSizeConstraint);
      sim::RandomNestedObjectAttr nested;
      if (property.nestedObjectField)
        nested =
            nestedObject(property.nestedObjectField, property.nestedObjectType,
                         property.nestedObjectStorageType,
                         property.nestedModeIndex, property.nestedObjectPath);
      sim::RandomMemberStorageAttr member;
      FlatSymbolRefAttr elementModeField;
      std::optional<uint64_t> elementModeStorage;
      if (property.storagePath) {
        member = sim::RandomMemberStorageAttr::get(
            context, property.storagePath, property.storageType,
            property.parentModeMask, property.staticModeMask);
        elementModeField = property.structMember.getElementModeField();
        elementModeStorage = property.structMember.getElementModeStorage();
      }
      if (getFixedRandomArrayLayout(property.type)) {
        if (auto bitmap =
                sim::get<sim::metadata::RandomArrayModeField>(property.source))
          elementModeField = bitmap;
        if (auto storage =
                sim::get<sim::metadata::StaticRandomArrayModeStorage>(
                    property.source))
          elementModeStorage = storage.getValue().getZExtValue();
      }
      std::optional<uint32_t> elementWidth;
      if (elementModeField || elementModeStorage)
        elementWidth = getFixedRandomArrayLayout(property.type)->elementWidth;
      sim::RandomCycleStateAttr cycle;
      if (property.isRandC) {
        Attribute key, position, domain;
        if (property.randcKeyField) {
          key = property.randcKeyField;
          position = property.randcPositionField;
          domain = property.structMember
                       ? property.structMember.getCycle().getDomain()
                       : randcDomainFieldSymbols.lookup(property.source);
        } else {
          key = property.randcKeyPath;
          position = property.randcPositionPath;
          domain =
              property.structMember
                  ? property.structMember.getCycle().getDomain()
                  : builder.getStringAttr(
                        staticRandCStatePaths.lookup(property.source).domain);
        }
        if (!key || !position || !domain) {
          emitError(getSemanticLocation(property.source))
              << "randc property has incomplete cyclic state";
          invalid = true;
          continue;
        }
        cycle = sim::RandomCycleStateAttr::get(context, key, position, domain);
      }
      std::optional<uint64_t> modeStorage;
      if (property.randomModeStorage)
        modeStorage = property.randomModeStorage.getValue().getZExtValue();
      sim::RandomContainerElementsAttr containerElements;
      if (property.containerElementsOf)
        containerElements = sim::RandomContainerElementsAttr::get(
            context, property.containerType, *property.containerElementsOf);
      propertyAttrs.push_back(sim::RandomPropertyAttr::get(
          context, property.field,
          property.field ? StringAttr{} : property.referencePath,
          /*symbol=*/{}, property.type, property.width, property.modeIndex,
          property.isSigned, property.isRandC, modeStorage, containerSize,
          nested, member, elementModeField, elementModeStorage, elementWidth,
          cycle, randomDomains(property.domains), containerElements));
    }
    sim::mark<sim::metadata::Randomize>(call);
    sim::set<sim::metadata::RandomReceiverIndex>(
        call, builder.getI32IntegerAttr(receiverIndex));
    sim::set<sim::metadata::RandomProperties>(
        call, builder.getArrayAttr(propertyAttrs));
    SmallVector<Attribute> containerPropertyAttrs;
    for (const RandomContainerProperty &property : containerProperties) {
      sim::RandomNestedObjectAttr nested;
      if (property.nestedObjectField)
        nested =
            nestedObject(property.nestedObjectField, property.nestedObjectType,
                         property.nestedObjectStorageType,
                         property.nestedModeIndex, property.nestedObjectPath);
      containerPropertyAttrs.push_back(sim::RandomContainerAttr::get(
          context, property.field, property.type, property.elementType,
          property.elementWidth, property.modeIndex, property.inertClassHandles,
          nested));
    }
    sim::set<sim::metadata::RandomContainerProperties>(
        call, builder.getArrayAttr(containerPropertyAttrs));
    SmallVector<Attribute> nestedConstraintModeAttrs;
    for (const NestedObjectPlan &plan : nestedObjectPlans) {
      if (plan.globalConstraintIndices.empty())
        continue;
      SmallVector<int64_t> indices(plan.globalConstraintIndices.begin(),
                                   plan.globalConstraintIndices.end());
      nestedConstraintModeAttrs.push_back(sim::RandomNestedConstraintsAttr::get(
          context,
          nestedObject(plan.field, plan.concreteType, plan.storageType,
                       plan.outerModeIndex, plan.nestedObjectPath),
          builder.getDenseI64ArrayAttr(indices)));
    }
    sim::set<sim::metadata::RandomNestedConstraintModes>(
        call, builder.getArrayAttr(nestedConstraintModeAttrs));
    SmallVector<Attribute> nestedHookAttrs;
    SmallVector<const NestedObjectPlan *> hookPlans;
    for (const NestedObjectPlan &plan : nestedObjectPlans)
      if (plan.preHook || plan.postHook)
        hookPlans.push_back(&plan);
    llvm::stable_sort(hookPlans, [](const NestedObjectPlan *left,
                                    const NestedObjectPlan *right) {
      return left->nestedObjectPath.size() < right->nestedObjectPath.size();
    });
    for (const NestedObjectPlan *planPointer : hookPlans) {
      const NestedObjectPlan &plan = *planPointer;
      auto hookAttr =
          [&](semantic::SVSubroutineSymbolOp hook) -> sim::RandomizeHookAttr {
        FailureOr<sim::RandomizeHookAttr> frozen = freezeHook(hook);
        if (failed(frozen)) {
          invalid = true;
          return {};
        }
        return *frozen;
      };
      nestedHookAttrs.push_back(sim::RandomNestedHooksAttr::get(
          context,
          nestedObject(plan.field, plan.concreteType, plan.storageType,
                       plan.outerModeIndex, plan.nestedObjectPath),
          hookAttr(plan.preHook), hookAttr(plan.postHook)));
    }
    sim::set<sim::metadata::RandomNestedHooks>(
        call, builder.getArrayAttr(nestedHookAttrs));
    SmallVector<Attribute> recursiveAliasGuardAttrs;
    for (const RecursiveAliasGuard &guard : recursiveAliasGuards)
      recursiveAliasGuardAttrs.push_back(sim::RandomAliasGuardAttr::get(
          context,
          nestedObject(guard.field, guard.concreteType, guard.storageType,
                       guard.outerModeIndex, guard.path),
          guard.aliasDepth));
    sim::set<sim::metadata::RandomRecursiveAliasGuards>(
        call, builder.getArrayAttr(recursiveAliasGuardAttrs));
    sim::set<sim::metadata::RandomTotalWidth>(
        call, builder.getI64IntegerAttr(totalWidth));
    sim::set<sim::metadata::RandomConstraintCount>(
        call, builder.getI32IntegerAttr(constraintGroups.size()));
    uint64_t fixedConstraintModes = 0;
    for (auto [index, group] : llvm::enumerate(constraintGroups))
      if (isConstraintModeFixed(group))
        fixedConstraintModes |= uint64_t{1} << index;
    sim::set<sim::metadata::RandomFixedConstraintModes>(
        call, builder.getI64IntegerAttr(fixedConstraintModes));
    sim::set<sim::metadata::ConstraintModeStaticStorages>(
        call, builder.getDenseI64ArrayAttr(*staticConstraintStorages));

    // Property arguments name object fields; they are compile-time controls,
    // not expressions evaluated by the randomize call. Once their exact set
    // has been frozen, remove them so capture analysis does not mistake the
    // names for ordinary unit-local reads.
    if (explicitPropertyList) {
      for (Operation *argument : explicitPropertyArguments)
        argument->erase();
      call->setAttr("argument_count", builder.getI64IntegerAttr(1));
      call->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({0}));
    }

    auto annotateConstraint = [&](Operation *constraint) {
      NestedObjectPlan *frozenNestedOwner =
          getNestedConstraintOwner(constraint);
      randomValueOwner = frozenNestedOwner;
      constraint->walk([&](Operation *nested) {
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        if (!reference)
          return;
        auto symbol = semanticSymbols.find(reference.getLeafReference());
        if (symbol == semanticSymbols.end())
          return;
        auto property =
            dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
        if ((!property ||
             property.getLifetime() != semantic::SVVariableLifetime::Static))
          if (auto field = classFieldSymbols.find(symbol->second);
              field != classFieldSymbols.end()) {
            sim::set<sim::metadata::ClassField>(nested, field->second);
            if (Type storageType =
                    classes.covergroupFieldStorageTypes.lookup(symbol->second))
              cov::set<cov::FieldStorageType>(nested,
                                              TypeAttr::get(storageType));
          }
        std::optional<unsigned> index =
            isa<semantic::SVMemberAccessExpressionOp>(nested)
                ? getNestedMemberIndex(nested)
                : resolveContainerElements(
                      nested, getRandomPropertyIndex(symbol->second));
        if (index && !sim::has<sim::metadata::RandomFunctionState>(nested)) {
          if (properties[*index].isContainerSize) {
            auto sizeCall = dyn_cast_or_null<semantic::SVCallExpressionOp>(
                nested->getParentOp());
            if (!sizeCall || sizeCall.getCalleeName() != "size") {
              // Shadow planning diagnosed the element reads it saw; a
              // member-access path to a container has no shadow.
              if (!diagnosedContainers.contains(*index))
                emitError(getSemanticLocation(nested))
                    << "constraints read the elements of a random dynamic "
                       "array or queue only through its own name";
              invalid = true;
            } else {
              sim::set<sim::metadata::RandomVariable>(
                  sizeCall, builder.getI32IntegerAttr(*index));
            }
          } else {
            sim::set<sim::metadata::RandomVariable>(
                nested, builder.getI32IntegerAttr(*index));
          }
        } else if (property && frozenNestedOwner &&
                   property.getLifetime() !=
                       semantic::SVVariableLifetime::Static &&
                   llvm::is_contained(frozenNestedOwner->hierarchy,
                                      getOwningClass(property))) {
          sim::set<sim::metadata::RandomNestedStateField>(
              nested, frozenNestedOwner->field);
          sim::set<sim::metadata::RandomNestedStateConcreteType>(
              nested, TypeAttr::get(frozenNestedOwner->concreteType));
          sim::set<sim::metadata::RandomNestedStateStorageType>(
              nested, TypeAttr::get(frozenNestedOwner->storageType));
          if (!frozenNestedOwner->nestedObjectPath.empty()) {
            SmallVector<Attribute> path;
            for (const RandomObjectPathElement &element :
                 frozenNestedOwner->nestedObjectPath)
              path.push_back(sim::RandomObjectStepAttr::get(
                  context, element.field,
                  cast<sim::ClassHandleType>(element.storageType),
                  cast<sim::ClassHandleType>(element.concreteType),
                  std::nullopt));
            sim::set<sim::metadata::RandomNestedStatePath>(
                nested, builder.getArrayAttr(path));
          }
        }
        if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
                semantic::SVSpecparamSymbolOp>(symbol->second))
          copyConstantSymbolValue(nested, symbol->second);
      });
      constraint->walk([&](Operation *nested) {
        if (!sim::has<sim::metadata::RandomFunctionState>(nested)) {
          if (auto index = getStructureMemberIndex(nested)) {
            Operation *target = properties[*index].isContainerSize
                                    ? nested->getParentOp()
                                    : nested;
            sim::set<sim::metadata::RandomVariable>(
                target, builder.getI32IntegerAttr(*index));
            if (target != nested)
              return;
          }
        }
        if (sim::has<sim::metadata::RandomVariable>(nested))
          return;
        if (!isa<semantic::SVMemberAccessExpressionOp,
                 semantic::SVElementSelectExpressionOp,
                 semantic::SVRangeSelectExpressionOp>(nested))
          return;
        FailureOr<std::optional<RandomConstraintPath>> path =
            getRandomValuePath(nested);
        if (failed(path)) {
          invalid = true;
          return;
        }
        if (!*path || !(**path).precise || (**path).isState)
          return;
        uint64_t globalOffset =
            randomPropertyOffsets[(**path).property] + (**path).offset;
        if (globalOffset > UINT32_MAX ||
            (**path).width > UINT32_MAX - globalOffset) {
          invalid = true;
          return;
        }
        sim::set<sim::metadata::RandomVariableBitOffset>(
            nested, builder.getI64IntegerAttr(globalOffset));
      });
      randomValueOwner = nullptr;
    };
    for (Operation *root : constraintRoots)
      annotateConstraint(root);
    return true;
  };

  // Preserve the distinction between the class-wide rand_mode builtin and a
  // property rand_mode builtin while the semantic declarations still exist.
  // The latter also needs the property's stable base-first randomization-plan
  // index; the unit pass sees only lowered class fields after preparation.
  auto freezeRandModeContract = [&](semantic::SVCallExpressionOp call) -> bool {
    if (call.getCalleeName() != "rand_mode")
      return false;
    if (sim::has<sim::metadata::RandMode>(call))
      return true;

    SmallVector<Operation *> callChildren = getChildren(call);
    if (callChildren.empty())
      return false;
    // IEEE 1800-2023 18.8: when the receiver names a rand class handle,
    // object.random_variable.rand_mode(bit) changes only that variable's
    // mode, not the modes inside the object it refers to. Slang binds such a
    // call to the referenced class's object-wide builtin.
    auto namesRandomVariable = [&](Operation *receiver) {
      while (isa<semantic::SVElementSelectExpressionOp>(receiver)) {
        SmallVector<Operation *> operands = getChildren(receiver);
        if (operands.size() != 2)
          return false;
        receiver = operands.front();
      }
      if (!isa<semantic::SVMemberAccessExpressionOp,
               semantic::SVNamedValueExpressionOp>(receiver))
        return false;
      auto reference =
          receiver->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      auto property =
          symbol != semanticSymbols.end()
              ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
              : semantic::SVClassPropertySymbolOp{};
      return property && property.getRandMode() != semantic::SVRandMode::None;
    };
    if (!call.getIsSystemCall() &&
        !(call.getHasThisClass() &&
          namesRandomVariable(callChildren.front()))) {
      auto reference = call->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      auto target =
          symbol != semanticSymbols.end()
              ? dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second)
              : semantic::SVSubroutineSymbolOp{};
      if (!target || !target.getIsBuiltin().value_or(false) ||
          target.getName().value_or("") != "rand_mode" ||
          !getOwningClass(target))
        return false;
      sim::mark<sim::metadata::RandMode>(call);

      semantic::SVClassTypeOp owner = getOwningClass(target);
      struct DynamicClass {
        semantic::SVClassTypeOp type;
        unsigned depth;
        SmallVector<int64_t> staticModeStorages;
        SmallVector<Attribute> elementFields;
      };
      SmallVector<DynamicClass> compatible;
      bool hasAdditionalModes = false;
      for (semantic::SVClassTypeOp candidate : classSources) {
        if (candidate.getIsAbstract() || candidate.getIsInterface())
          continue;
        SmallVector<semantic::SVClassTypeOp> hierarchy;
        if (failed(collectClassHierarchy(candidate, hierarchy, "rand_mode"))) {
          invalid = true;
          return true;
        }
        if (!llvm::is_contained(hierarchy, owner))
          continue;
        SmallVector<int64_t> storages;
        SmallVector<Attribute> elementFields;
        for (semantic::SVClassTypeOp current : hierarchy) {
          for (Operation *member : getChildren(current)) {
            auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
            if (!property ||
                property.getRandMode() == semantic::SVRandMode::None)
              continue;
            FailureOr<Type> propertyType = getNormalizedSemanticType(property);
            auto layout = succeeded(propertyType)
                              ? getFixedRandomArrayLayout(*propertyType)
                              : std::nullopt;
            auto bitmap =
                sim::get<sim::metadata::RandomArrayModeField>(property);
            auto elementStorage =
                sim::get<sim::metadata::StaticRandomArrayModeStorage>(property);
            if (layout && (bitmap || elementStorage))
              elementFields.push_back(sim::RandomElementModesAttr::get(
                  context, layout->elementCount, bitmap,
                  bitmap ? std::nullopt
                         : std::optional<uint64_t>(
                               elementStorage.getValue().getZExtValue())));
            if (auto members =
                    sim::get<sim::metadata::RandomStructMembers>(property))
              for (auto member :
                   members.getAsRange<sim::RandomStructMemberAttr>()) {
                auto memberLayout = getFixedRandomArrayLayout(member.getType());
                FlatSymbolRefAttr memberBitmap = member.getElementModeField();
                std::optional<uint64_t> memberStorage =
                    member.getElementModeStorage();
                if (!memberLayout || (!memberBitmap && !memberStorage))
                  continue;
                elementFields.push_back(sim::RandomElementModesAttr::get(
                    context, memberLayout->elementCount, memberBitmap,
                    memberBitmap ? std::nullopt : memberStorage));
              }
            if (property.getLifetime() != semantic::SVVariableLifetime::Static)
              continue;
            auto storage =
                sim::get<sim::metadata::StaticRandomModeStorage>(property);
            if (!storage || storage.getValue().isNegative() ||
                storage.getValue().getActiveBits() > 63) {
              emitError(getSemanticLocation(property))
                  << "static random property has no valid shared rand_mode "
                     "storage";
              invalid = true;
              return true;
            }
            storages.push_back(
                static_cast<int64_t>(storage.getValue().getZExtValue()));
          }
        }
        hasAdditionalModes |= !storages.empty() || !elementFields.empty();
        compatible.push_back({candidate,
                              static_cast<unsigned>(hierarchy.size()),
                              std::move(storages), std::move(elementFields)});
      }
      if (hasAdditionalModes) {
        llvm::sort(compatible,
                   [&](const DynamicClass &lhs, const DynamicClass &rhs) {
                     if (lhs.depth != rhs.depth)
                       return lhs.depth > rhs.depth;
                     return classSymbols.lookup(lhs.type).getValue() <
                            classSymbols.lookup(rhs.type).getValue();
                   });
        SmallVector<Attribute> dispatch;
        for (const DynamicClass &entry : compatible) {
          StringAttr className = classSymbols.lookup(entry.type);
          if (!className) {
            emitError(getSemanticLocation(entry.type))
                << "rand_mode dispatch class has no prepared symbol";
            invalid = true;
            return true;
          }
          FlatSymbolRefAttr classSymbol =
              FlatSymbolRefAttr::get(context, className.getValue());
          dispatch.push_back(sim::RandModeDispatchAttr::get(
              context, classSymbol,
              builder.getDenseI64ArrayAttr(entry.staticModeStorages),
              builder.getArrayAttr(entry.elementFields)));
        }
        sim::set<sim::metadata::RandModeStaticDispatch>(
            call, builder.getArrayAttr(dispatch));
      }
      return true;
    }

    Operation *propertyExpression = callChildren.front();
    unsigned selectionCount = 0;
    while (isa<semantic::SVElementSelectExpressionOp>(propertyExpression)) {
      SmallVector<Operation *> operands = getChildren(propertyExpression);
      if (operands.size() != 2)
        return false;
      propertyExpression = operands.front();
      ++selectionCount;
    }
    SmallVector<int64_t> structurePath;
    while (isa<semantic::SVMemberAccessExpressionOp>(propertyExpression)) {
      auto operands = getChildren(propertyExpression);
      auto type =
          operands.size() == 1
              ? operands.front()->getAttrOfType<TypeAttr>("semantic_type")
              : TypeAttr{};
      auto structure =
          type ? dyn_cast<semantic::SourceAggregateType>(type.getValue())
               : semantic::SourceAggregateType{};
      if (!structure || structure.getIsPacked() || structure.getIsUnion())
        break;
      auto ordinal =
          propertyExpression->getAttrOfType<IntegerAttr>("field_ordinal");
      if (!ordinal || ordinal.getValue().isNegative() ||
          ordinal.getValue().getActiveBits() > 31) {
        emitError(getSemanticLocation(call))
            << "structure rand_mode member path is malformed";
        invalid = true;
        return true;
      }
      structurePath.insert(structurePath.begin(), ordinal.getInt());
      propertyExpression = operands.front();
    }
    auto member =
        dyn_cast<semantic::SVMemberAccessExpressionOp>(propertyExpression);
    auto named =
        dyn_cast<semantic::SVNamedValueExpressionOp>(propertyExpression);
    auto reference = member || named
                         ? propertyExpression->getAttrOfType<SymbolRefAttr>(
                               "referenced_symbol")
                         : SymbolRefAttr{};
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    auto property =
        symbol != semanticSymbols.end()
            ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
            : semantic::SVClassPropertySymbolOp{};
    if (!property)
      return false;
    if (property.getRandMode() == semantic::SVRandMode::None) {
      emitError(getSemanticLocation(call))
          << "rand_mode selects a variable that is not declared rand or randc";
      invalid = true;
      return true;
    }

    auto owner =
        dyn_cast_or_null<semantic::SVClassTypeOp>(property->getParentOp());
    if (!owner)
      return false;
    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(owner, hierarchy, "rand_mode"))) {
      invalid = true;
      return true;
    }

    unsigned propertyIndex = 0;
    bool found = false;
    for (semantic::SVClassTypeOp classType : hierarchy) {
      for (Operation *classMember : getChildren(classType)) {
        auto candidate =
            dyn_cast<semantic::SVClassPropertySymbolOp>(classMember);
        if (!candidate || candidate.getRandMode() == semantic::SVRandMode::None)
          continue;
        if (candidate == property) {
          found = true;
          break;
        }
        ++propertyIndex;
        if (auto members =
                sim::get<sim::metadata::RandomStructMembers>(candidate))
          propertyIndex += members.size();
      }
      if (found)
        break;
    }
    if (!found || propertyIndex >= 64) {
      emitError(getSemanticLocation(call))
          << "property rand_mode exceeds the 64-property executable boundary";
      invalid = true;
      return true;
    }
    sim::mark<sim::metadata::RandMode>(call);
    FailureOr<Type> propertyType = getNormalizedSemanticType(property);
    FlatSymbolRefAttr selectedBitmap;
    IntegerAttr selectedStorage;
    if (auto members = sim::get<sim::metadata::RandomStructMembers>(property)) {
      bool isStatic =
          property.getLifetime() == semantic::SVVariableLifetime::Static;
      uint64_t rootBit = uint64_t{1} << (isStatic ? 0 : propertyIndex);
      uint64_t familyMask = 0;
      uint64_t selectionMask = structurePath.empty() ? rootBit : 0;
      SmallVector<Attribute> elementFields;
      for (auto [index, member] :
           llvm::enumerate(members.getAsRange<sim::RandomStructMemberAttr>())) {
        uint64_t modeIndex = isStatic ? index + 1 : member.getModeIndex();
        if (modeIndex >= 64) {
          emitError(getSemanticLocation(call))
              << "structure rand_mode exceeds its 64-bit mode inventory";
          invalid = true;
          return true;
        }
        uint64_t bit = uint64_t{1} << modeIndex;
        familyMask |= bit;
        ArrayRef<int64_t> path = member.getPath().asArrayRef();
        if (structurePath.size() > path.size() ||
            !llvm::equal(ArrayRef<int64_t>(structurePath),
                         path.take_front(structurePath.size())))
          continue;
        selectionMask |= bit;
        FlatSymbolRefAttr bitmap = member.getElementModeField();
        IntegerAttr storage;
        if (std::optional<uint64_t> elementStorage =
                member.getElementModeStorage())
          storage = builder.getI64IntegerAttr(*elementStorage);
        Type type = member.getType();
        if (path.size() == structurePath.size()) {
          propertyType = type;
          selectedBitmap = bitmap;
          selectedStorage = storage;
        }
        if (!selectionCount)
          if (auto layout = getFixedRandomArrayLayout(type);
              layout && (bitmap || storage))
            elementFields.push_back(sim::RandomElementModesAttr::get(
                context, layout->elementCount, bitmap,
                bitmap ? std::nullopt
                       : std::optional<uint64_t>(
                             storage.getValue().getZExtValue())));
      }
      FailureOr<Type> selectedType =
          getNormalizedSemanticType(callChildren.front());
      if ((!structurePath.empty() && !selectionMask) ||
          (callChildren.size() == 1 && succeeded(selectedType) &&
           isa<sim::UnpackedStructType, sim::UnpackedArrayType>(
               *selectedType))) {
        emitError(getSemanticLocation(call))
            << (!selectionMask
                    ? "rand_mode selects a structure member that is not "
                      "declared rand or randc"
                    : "rand_mode() queries require a singular random member");
        invalid = true;
        return true;
      }
      sim::set<sim::metadata::RandModeStructDepth>(
          call, builder.getI32IntegerAttr(structurePath.size()));
      sim::set<sim::metadata::RandModeSelectionMask>(
          call, builder.getIntegerAttr(builder.getI64Type(),
                                       APInt(64, selectionMask)));
      sim::set<sim::metadata::RandModeAncestorMask>(
          call, builder.getIntegerAttr(
                    builder.getI64Type(),
                    APInt(64, structurePath.empty() ? 0 : rootBit)));
      sim::set<sim::metadata::RandModeFamilyMask>(
          call,
          builder.getIntegerAttr(builder.getI64Type(), APInt(64, familyMask)));
      if (!elementFields.empty())
        sim::set<sim::metadata::RandModeStructElementFields>(
            call, builder.getArrayAttr(elementFields));
    } else if (!structurePath.empty()) {
      emitError(getSemanticLocation(call))
          << "rand_mode structure has no qualified member inventory";
      invalid = true;
      return true;
    }
    auto arrayLayout = succeeded(propertyType)
                           ? getFixedRandomArrayLayout(*propertyType)
                           : std::nullopt;
    if (arrayLayout) {
      FailureOr<Type> selectedType =
          getNormalizedSemanticType(callChildren.front());
      if (callChildren.size() == 1 && succeeded(selectedType) &&
          isa<sim::UnpackedArrayType>(*selectedType)) {
        emitError(getSemanticLocation(call))
            << "rand_mode() queries require a singular array element";
        invalid = true;
        return true;
      }
      auto bitmap =
          selectedBitmap
              ? selectedBitmap
              : sim::get<sim::metadata::RandomArrayModeField>(property);
      auto storage =
          selectedStorage
              ? selectedStorage
              : sim::get<sim::metadata::StaticRandomArrayModeStorage>(property);
      if (!bitmap && !storage) {
        emitError(getSemanticLocation(call))
            << "array rand_mode has no element mode inventory";
        invalid = true;
        return true;
      }
      if (bitmap)
        sim::set<sim::metadata::RandModeArrayField>(call, bitmap);
      else
        sim::set<sim::metadata::RandModeArrayStorage>(call, storage);
      sim::set<sim::metadata::RandModeArrayType>(call,
                                                 TypeAttr::get(*propertyType));
    } else if (selectionCount) {
      emitError(getSemanticLocation(call))
          << "selected rand_mode requires a fixed unpacked numeric array";
      invalid = true;
      return true;
    }
    if (property.getLifetime() == semantic::SVVariableLifetime::Static) {
      auto storage = sim::get<sim::metadata::StaticRandomModeStorage>(property);
      if (!storage || storage.getValue().isNegative() ||
          storage.getValue().getActiveBits() > 63) {
        emitError(getSemanticLocation(call))
            << "static property rand_mode has no valid shared storage";
        invalid = true;
        return true;
      }
      sim::set<sim::metadata::RandModeStaticStorage>(call, storage);
    } else {
      sim::set<sim::metadata::RandModeProperty>(
          call, builder.getI32IntegerAttr(propertyIndex));
    }
    return true;
  };

  // A class-wide constraint_mode call is a builtin method, while a named
  // constraint-block call is represented as a system call whose first child
  // is a member access. Freeze both forms and assign named blocks the same
  // base-first index used by the effective inherited constraint set.
  auto freezeConstraintModeContract =
      [&](semantic::SVCallExpressionOp call) -> bool {
    if (call.getCalleeName() != "constraint_mode")
      return false;
    if (sim::has<sim::metadata::ConstraintMode>(call))
      return true;

    SmallVector<Operation *> callChildren = getChildren(call);
    if (callChildren.empty())
      return false;
    if (!call.getIsSystemCall()) {
      auto reference = call->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      auto target =
          symbol != semanticSymbols.end()
              ? dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second)
              : semantic::SVSubroutineSymbolOp{};
      if (!target || !target.getIsBuiltin().value_or(false) ||
          target.getName().value_or("") != "constraint_mode" ||
          !getOwningClass(target))
        return false;
      semantic::SVClassTypeOp owner = getOwningClass(target);
      SmallVector<semantic::SVClassTypeOp> hierarchy;
      if (failed(collectClassHierarchy(owner, hierarchy, "constraint_mode"))) {
        invalid = true;
        return true;
      }
      modeControlledClasses.insert(owner);
      modeControlledAncestors.insert(hierarchy.begin(), hierarchy.end());
      SmallVector<EffectiveConstraintGroup> groups;
      collectEffectiveConstraints(hierarchy, groups);
      if (groups.size() > 64) {
        emitError(getSemanticLocation(call))
            << "constraint_mode exceeds the 64-block executable boundary";
        invalid = true;
        return true;
      }
      FailureOr<SmallVector<int64_t>> staticStorages =
          collectStaticConstraintStorages(groups, getSemanticLocation(call));
      if (failed(staticStorages)) {
        invalid = true;
        return true;
      }
      sim::mark<sim::metadata::ConstraintMode>(call);
      sim::set<sim::metadata::ConstraintModeStaticStorages>(
          call, builder.getDenseI64ArrayAttr(*staticStorages));
      return true;
    }

    // IEEE 1800-2017 18.9: the receiver names a constraint block, which a
    // method of the owning class may name on its own. The frontend spells the
    // qualified form as a member access and the implicit-`this` form as a
    // direct reference to the block symbol; both identify the same block.
    auto member =
        dyn_cast<semantic::SVMemberAccessExpressionOp>(callChildren.front());
    auto implicitReceiver =
        dyn_cast<semantic::SVArbitrarySymbolExpressionOp>(callChildren.front());
    auto reference =
        member ? member->getAttrOfType<SymbolRefAttr>("referenced_symbol")
        : implicitReceiver ? implicitReceiver->getAttrOfType<SymbolRefAttr>(
                                 "referenced_symbol")
                           : SymbolRefAttr{};
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    auto constraint =
        symbol != semanticSymbols.end()
            ? dyn_cast<semantic::SVConstraintBlockSymbolOp>(symbol->second)
            : semantic::SVConstraintBlockSymbolOp{};
    auto owner = constraint ? dyn_cast_or_null<semantic::SVClassTypeOp>(
                                  constraint->getParentOp())
                            : semantic::SVClassTypeOp{};
    if (!constraint || !owner)
      return false;

    SmallVector<semantic::SVClassTypeOp> hierarchy;
    if (failed(collectClassHierarchy(owner, hierarchy, "constraint_mode"))) {
      invalid = true;
      return true;
    }
    SmallVector<EffectiveConstraintGroup> groups;
    collectEffectiveConstraints(hierarchy, groups);
    if (groups.size() > 64) {
      emitError(getSemanticLocation(call))
          << "constraint_mode exceeds the 64-block executable boundary";
      invalid = true;
      return true;
    }

    std::optional<StringRef> targetName = constraint.getName();
    if (targetName)
      modeControlledBlockNames.insert(*targetName);
    std::optional<unsigned> constraintIndex;
    for (auto [index, group] : llvm::enumerate(groups)) {
      bool matches = llvm::is_contained(group, constraint);
      if (!matches && targetName && !group.empty())
        matches = group.front().getName() == targetName;
      if (matches) {
        constraintIndex = index;
        break;
      }
    }
    if (!constraintIndex) {
      emitError(getSemanticLocation(call))
          << "constraint_mode cannot resolve its effective constraint block";
      invalid = true;
      return true;
    }
    sim::mark<sim::metadata::ConstraintMode>(call);
    sim::set<sim::metadata::ConstraintModeBlock>(
        call, builder.getI32IntegerAttr(*constraintIndex));
    FailureOr<SmallVector<int64_t>> staticStorages =
        collectStaticConstraintStorages(groups, getSemanticLocation(call));
    if (failed(staticStorages)) {
      invalid = true;
      return true;
    }
    if ((*staticStorages)[*constraintIndex] >= 0)
      sim::set<sim::metadata::ConstraintModeStaticStorage>(
          call, builder.getI64IntegerAttr((*staticStorages)[*constraintIndex]));
    return true;
  };

  auto freezeObjectRandomDispatch =
      [&](semantic::SVCallExpressionOp call) -> bool {
    StringRef name = call.getCalleeName();
    if (name != "get_randstate" && name != "set_randstate" && name != "srandom")
      return false;
    if (sim::has<sim::metadata::ObjectRandomDispatchClasses>(call))
      return true;
    SmallVector<Operation *> children = getChildren(call);
    if (children.empty())
      return false;
    auto typeAttr = children.front()->getAttrOfType<TypeAttr>("semantic_type");
    auto receiverType =
        typeAttr ? dyn_cast<semantic::ClassHandleType>(typeAttr.getValue())
                 : semantic::ClassHandleType{};
    if (!receiverType)
      return false;
    auto foundClass =
        semanticClasses.find(receiverType.getClassName().getLeafReference());
    if (foundClass == semanticClasses.end() ||
        !foundClass->second.getIsInterface())
      return false;

    FailureOr<SmallVector<CompatibleConcreteClass>> compatible =
        getCompatibleConcreteClasses(foundClass->second,
                                     "object random-stream dispatch");
    if (failed(compatible)) {
      invalid = true;
      return true;
    }
    llvm::sort(*compatible, [&](const CompatibleConcreteClass &lhs,
                                const CompatibleConcreteClass &rhs) {
      if (lhs.depth != rhs.depth)
        return lhs.depth > rhs.depth;
      return classSymbols.lookup(lhs.classType).getValue() <
             classSymbols.lookup(rhs.classType).getValue();
    });
    SmallVector<Attribute> classes;
    for (const CompatibleConcreteClass &entry : *compatible)
      classes.push_back(FlatSymbolRefAttr::get(
          context, classSymbols.lookup(entry.classType).getValue()));
    sim::set<sim::metadata::ObjectRandomDispatchClasses>(
        call, builder.getArrayAttr(classes));
    return true;
  };

  // The capture inventory must see class constraints after they have been
  // cloned into their calling code unit. In particular, package and design
  // variables referenced by a class constraint are ordinary unit captures.
  SmallVector<semantic::SVCallExpressionOp> semanticCalls;
  semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
    semanticCalls.push_back(call);
    if (call.getHasThisClass())
      freezeVirtualInterfaceReceiverMembers(call, getFirstChild(call),
                                            call.getReferencedSymbolAttr(),
                                            semanticSymbols, builder);
  });
  // An unqualified class builtin uses the enclosing method's this (8.11,
  // lrm-2023.txt:11705–11709). Materialize it before planning mode changes
  // (18.8–18.9, lines 36301–36313 and 36405–36417) and object RNG calls
  // (18.13.3–18.13.5, lines 36752–36782).
  for (semantic::SVCallExpressionOp call : semanticCalls) {
    if (call.getHasThisClass() || call.getIsSystemCall() ||
        !llvm::StringSwitch<bool>(call.getCalleeName())
             .Cases({"rand_mode", "constraint_mode", "srandom", "get_randstate",
                     "set_randstate"},
                    true)
             .Default(false))
      continue;
    auto reference = call.getReferencedSymbolAttr();
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    if (symbol == semanticSymbols.end())
      continue;
    auto target = dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second);
    if (!target || !target.getIsBuiltin().value_or(false) ||
        !getOwningClass(target))
      continue;
    if (Operation *receiver = createEnclosingThis(call)) {
      // A symbol call places the receiver before arguments. System
      // randomize() appends its receiver after any inline constraints.
      call->getRegion(0).front().push_front(receiver);
      call.setHasThisClass(true);
    }
  }
  // Randomize plans record which constraint blocks no constraint_mode() call
  // can disable, so resolve every such call first.
  for (semantic::SVCallExpressionOp call : semanticCalls)
    freezeConstraintModeContract(call);
  for (semantic::SVCallExpressionOp call : semanticCalls)
    if (!freezeRandModeContract(call) && !freezeConstraintModeContract(call) &&
        !freezeObjectRandomDispatch(call))
      freezeRandomizeContract(call);
  if (invalid)
    return abort();

  // Freeze static property selections before capture analysis. Such a member
  // is an addressable class-wide storage root, while its object prefix is only
  // an evaluated qualifier and must not be classified as the assigned base.
  semanticRoot->walk([&](semantic::SVMemberAccessExpressionOp member) {
    freezeVirtualInterfaceReceiverMembers(member, getFirstChild(member),
                                          member.getReferencedSymbol(),
                                          semanticSymbols, builder);
    auto symbol =
        semanticSymbols.find(member.getReferencedSymbol().getLeafReference());
    auto property =
        symbol != semanticSymbols.end()
            ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
            : semantic::SVClassPropertySymbolOp{};
    if (property &&
        property.getLifetime() == semantic::SVVariableLifetime::Static)
      sim::mark<sim::metadata::StaticClassProperty>(member);
  });

  // A randsequence's production declarations are symbols owned by the
  // statement's automatic grammar scope. Symbols must remain in the semantic
  // symbol table, but their executable production graph must participate in
  // capture analysis and must later be cloned into an isolated simulation
  // function. Freeze that graph into non-symbol semantic nodes beneath the
  // statement. References retain the source symbols' globally unique leaf
  // names, which is the same stable identity used by the preparation symbol
  // index and by production-item references.
  SmallVector<semantic::SVRandSequenceStatementOp> randSequences;
  semanticRoot->walk([&](semantic::SVRandSequenceStatementOp statement) {
    randSequences.push_back(statement);
  });
  auto getSemanticSymbolReference = [&](Operation *symbol) {
    SmallVector<StringAttr> path;
    for (Operation *current = symbol; current; current = current->getParentOp())
      if (isa<SymbolOpInterface>(current))
        path.push_back(SymbolTable::getSymbolName(current));
    std::reverse(path.begin(), path.end());
    SmallVector<FlatSymbolRefAttr> nested;
    for (StringAttr name : ArrayRef(path).drop_front())
      nested.push_back(FlatSymbolRefAttr::get(name));
    return SymbolRefAttr::get(path.front(), nested);
  };
  for (semantic::SVRandSequenceStatementOp statement : randSequences) {
    auto firstReference =
        statement->getAttrOfType<SymbolRefAttr>("first_production");
    auto first = firstReference
                     ? semanticSymbols.find(firstReference.getLeafReference())
                     : semanticSymbols.end();
    auto firstProduction =
        first != semanticSymbols.end()
            ? dyn_cast<semantic::SVRandSeqProductionSymbolOp>(first->second)
            : semantic::SVRandSeqProductionSymbolOp{};
    if (!firstProduction) {
      emitError(getSemanticLocation(statement))
          << "randsequence cannot resolve its first production";
      invalid = true;
      continue;
    }

    SmallVector<semantic::SVRandSeqProductionSymbolOp> productions;
    for (Operation *child : getChildren(firstProduction->getParentOp()))
      if (auto production =
              dyn_cast<semantic::SVRandSeqProductionSymbolOp>(child))
        productions.push_back(production);
    auto expectedCount = getUnsigned64(
        statement->getAttrOfType<IntegerAttr>("production_count"));
    if (!expectedCount || *expectedCount != productions.size()) {
      emitError(getSemanticLocation(statement))
          << "randsequence production inventory does not match its frozen "
             "production_count";
      invalid = true;
      continue;
    }

    Region &statementRegion = statement.getBody();
    if (statementRegion.empty())
      statementRegion.emplaceBlock();
    OpBuilder productionBuilder(&statementRegion.front(),
                                statementRegion.front().end());
    for (semantic::SVRandSeqProductionSymbolOp production : productions) {
      SmallVector<Attribute> formalArguments;
      SmallVector<Operation *> formalDefaultOperands;
      for (Operation *child : getChildren(production)) {
        auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
        if (!formal)
          continue;
        NamedAttrList attributes(formal->getAttrs());
        attributes.set("referenced_symbol", getSemanticSymbolReference(formal));
        attributes.set("referenced_path",
                       builder.getStringAttr(getHierarchyName(formal)));
        SmallVector<Operation *> defaults = getChildren(formal);
        attributes.set("default_operand_count",
                       builder.getI64IntegerAttr(defaults.size()));
        formalArguments.push_back(
            DictionaryAttr::get(context, attributes.getAttrs()));
        llvm::append_range(formalDefaultOperands, defaults);
      }

      SmallVector<Attribute> ruleVariables;
      auto ruleBlocks = production->getAttrOfType<ArrayAttr>("rule_blocks");
      if (!ruleBlocks) {
        emitError(getSemanticLocation(production))
            << "randsequence production has no frozen rule-block inventory";
        invalid = true;
        break;
      }
      for (Attribute attribute : ruleBlocks) {
        auto reference = dyn_cast<SymbolRefAttr>(attribute);
        auto found = reference
                         ? semanticSymbols.find(reference.getLeafReference())
                         : semanticSymbols.end();
        Operation *ruleBlock =
            found != semanticSymbols.end() ? found->second : nullptr;
        if (!ruleBlock) {
          emitError(getSemanticLocation(production))
              << "randsequence production cannot resolve a rule block";
          invalid = true;
          break;
        }
        SmallVector<Attribute> variables;
        for (Operation *child : getChildren(ruleBlock)) {
          auto variable = dyn_cast<semantic::SVVariableSymbolOp>(child);
          if (!variable)
            continue;
          NamedAttrList attributes(variable->getAttrs());
          attributes.set("referenced_symbol",
                         getSemanticSymbolReference(variable));
          attributes.set("referenced_path",
                         builder.getStringAttr(getHierarchyName(variable)));
          variables.push_back(
              DictionaryAttr::get(context, attributes.getAttrs()));
        }
        ruleVariables.push_back(builder.getArrayAttr(variables));
      }
      if (invalid)
        break;

      NamedAttrList attributes(production->getAttrs());
      attributes.erase(SymbolTable::getSymbolAttrName());
      attributes.erase("name");
      attributes.erase("hierarchical_name");
      attributes.set("referenced_symbol",
                     getSemanticSymbolReference(production));
      attributes.set("referenced_path",
                     builder.getStringAttr(getHierarchyName(production)));
      attributes.set("production_name", production.getNameAttr());
      attributes.set("formal_arguments", builder.getArrayAttr(formalArguments));
      attributes.set("rule_variables", builder.getArrayAttr(ruleVariables));

      OperationState state(
          getSemanticLocation(production),
          semantic::SVFrozenRandSeqProductionOp::getOperationName());
      state.addAttributes(attributes);
      state.addRegion();
      Operation *frozen = productionBuilder.create(state);
      Block *body = new Block;
      frozen->getRegion(0).push_back(body);
      OpBuilder bodyBuilder(body, body->end());
      for (Operation *operand : formalDefaultOperands)
        bodyBuilder.clone(*operand);
      for (Operation *child : getChildren(production)) {
        if (!isa<SymbolOpInterface>(child))
          bodyBuilder.clone(*child);
      }
    }
  }
  if (invalid)
    return abort();

  // IEEE 1800-2023 14.13 and 14.15: an event expression, wait condition, or
  // implicit sensitivity that reads a clocking input observes its sampled
  // value, which changes only when the clocking block publishes a new sample
  // in Observed. The raw clock and source change at other times, so give each
  // clocking input read where changes are observed one private storage that
  // its sampler writes after each update; readers that observe changes depend
  // on that storage. Function bodies count because always_comb and
  // always_latch are sensitive to what a called function reads (9.2.2.2.1).
  {
    auto publishClockingInputs = [&](Operation *root) {
      root->walk([&](Operation *nested) {
        auto direction =
            nested->getAttrOfType<semantic::SVArgumentDirectionAttr>(
                clockingAccessDirectionAttrName);
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        if (!nested->hasAttr(clockingVariableAttrName) || !direction ||
            direction.getValue() == semantic::SVArgumentDirection::Out ||
            !reference)
          return;
        auto symbol = semanticSymbols.find(reference.getLeafReference());
        if (symbol == semanticSymbols.end() ||
            !isa<semantic::SVClockVarSymbolOp>(symbol->second))
          return;
        StringRef clockVariable = getHierarchyName(symbol->second);
        std::string path = getClockingSamplePath(clockVariable);
        if (clockVariable.empty() || descriptors.contains(path))
          return;
        FailureOr<Type> type = getNormalizedSemanticType(symbol->second);
        if (failed(type) || nextStorageId == UINT64_MAX) {
          emitError(getSemanticLocation(nested))
              << "clocking input has no private sample storage";
          invalid = true;
          return;
        }
        uint64_t id = nextStorageId++;
        uint64_t scopeID = scopes.lookup(symbol->second);
        DescriptorInfo sample{DescriptorInfo::Kind::Storage, id, scopeID, *type,
                              sim::NetResolutionKind::Wire};
        sample.rootType = *type;
        descriptors[path] = sample;
        sim::SimStorageDeclOp::create(
            builder, getSemanticLocation(symbol->second), id, scopeID, *type,
            sim::Lifetime::Design, builder.getStringAttr(path),
            builder.getStringAttr("__talos_clocking_sample"),
            schedule::ComputeObservabilityKindAttr{},
            sim::VPITypeSemanticsAttr{});
      });
    };
    for (const PreparedUnit &unit : preparedUnits.units) {
      switch (unit.entryKind) {
      case sim::EntryKind::Observer:
      case sim::EntryKind::AlwaysComb:
      case sim::EntryKind::AlwaysLatch:
      case sim::EntryKind::Continuous:
      case sim::EntryKind::PortInput:
      case sim::EntryKind::PortOutput:
      case sim::EntryKind::Function:
        publishClockingInputs(unit.source);
        break;
      default:
        unit.source->walk([&](semantic::SVImplicitEventControlOp control) {
          publishClockingInputs(control->getParentOp());
        });
        break;
      }
    }
  }
  if (invalid)
    return abort();

  // IEEE 1800-2023 38.32: under --vpi=full, each object whose delays VPI
  // may rewrite keeps its active delays in cells: 2-state i64 storage words
  // that start at its compiled delays in the initial state image and that
  // vpi_put_delays stores. The object's actor or coordinator captures the
  // cells and loads them where it would use constant delays.
  llvm::DenseMap<Operation *,
                 SmallVector<std::pair<std::string, DescriptorInfo>, 3>>
      delayCellCaptures;
  auto allocateDelayCells =
      [&](sim::SimVPIObjectAnchorOp anchor,
          Operation *reader) -> FailureOr<DenseI64ArrayAttr> {
    auto owner = sim::getVPIDelayCellOwner(anchor);
    if (!owner) {
      anchor.emitOpError("delay cells require a VPI-writable delay");
      return failure();
    }
    auto existing = sim::get<sim::metadata::VpiDelayCells>(anchor);
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPoint(anchor);
    Type i64 = builder.getI64Type();
    SmallVector<int64_t, 3> ids;
    for (auto [slot, delay] : llvm::enumerate(owner->delays)) {
      std::string path =
          (anchor.getSymName() + ".$vpi_delay_cell_" + Twine(slot)).str();
      if (existing) {
        delayCellCaptures[reader].push_back({path, descriptors.at(path)});
        continue;
      }
      if (descriptors.count(path) || nextStorageId == UINT64_MAX) {
        anchor.emitOpError("VPI delay cell has no unique storage");
        return failure();
      }
      uint64_t id = nextStorageId++;
      DescriptorInfo cell{DescriptorInfo::Kind::Storage, id,
                          anchor.getEnclosingScopeId(), i64,
                          sim::NetResolutionKind::Wire};
      cell.rootType = i64;
      descriptors[path] = cell;
      auto storage = sim::SimStorageDeclOp::create(
          builder, anchor.getLoc(), id, anchor.getEnclosingScopeId(), i64,
          sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_vpi_delay_cell"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
      sim::set<sim::metadata::InitialValue>(storage,
                                            builder.getI64IntegerAttr(delay));
      ids.push_back(static_cast<int64_t>(id));
      delayCellCaptures[reader].push_back({path, cell});
    }
    if (existing)
      return existing;
    auto cells = builder.getDenseI64ArrayAttr(ids);
    sim::set<sim::metadata::VpiDelayCells>(anchor, cells);
    return cells;
  };
  // The writable gates below need the transitive foreign-code summary. The
  // delay cells they allocate are not yet descriptors here; no unit names one,
  // and none starts with the automatic-local prefix the analysis reserves.
  FailureOr<PreparedCaptures> preparedCaptures = analyzeCodeUnitCaptures(
      preparedUnits, descriptors, semanticSymbols, classSources);
  if (failed(preparedCaptures))
    return abort();
  llvm::DenseMap<uint64_t, DenseI64ArrayAttr> primitiveDelayCells;
  llvm::DenseMap<uint64_t, FlatSymbolRefAttr> undelayedWritableGates;
  if (preserveVPIMethodBindings) {
    SymbolTableCollection primitiveSymbols;
    llvm::DenseMap<uint64_t, sim::SimCodeUnitDeclOp> primitiveCodeUnits;
    if (enableVPITimingWrites)
      for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>())
        primitiveCodeUnits[unit.getId()] = unit;
    for (const PreparedUnit &unit : preparedUnits.units) {
      auto source =
          dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit.source);
      auto delays = source ? source->getAttrOfType<DenseI64ArrayAttr>(
                                 "vpi_primitive_delay_fs")
                           : DenseI64ArrayAttr{};
      if (!delays)
        continue;
      auto name = sim::get<sim::metadata::VpiAnchor>(source);
      auto anchor =
          name ? primitiveSymbols.lookupSymbolIn<sim::SimVPIObjectAnchorOp>(
                     design, name)
               : sim::SimVPIObjectAnchorOp{};
      if (!anchor ||
          anchor.getVpiKind() != uint32_t(reflection::VPIObjectKind::Gate))
        continue;
      auto toTicks = [&](ArrayRef<int64_t> values,
                         SmallVectorImpl<int64_t> &out) {
        for (int64_t value : values) {
          if (value < 0 || uint64_t(value) % designPrecisionFs)
            return false;
          out.push_back(uint64_t(value) / designPrecisionFs);
        }
        return true;
      };
      SmallVector<int64_t, 3> ticks;
      if (delays.empty() || delays.size() > 3 ||
          !toTicks(delays.asArrayRef(), ticks)) {
        source.emitOpError("invalid effective primitive propagation delay");
        return abort();
      }
      sim::set<sim::metadata::VpiPrimitiveDelays>(
          anchor, builder.getDenseI64ArrayAttr(ticks));
      auto phase =
          source->getAttrOfType<IntegerAttr>("vpi_primitive_delay_phase");
      if (!phase || !phase.getType().isSignlessInteger(32) ||
          phase.getUInt() >= 3)
        continue;
      auto banks = source->getAttrOfType<DenseI64ArrayAttr>(
          "vpi_primitive_delay_banks_fs");
      SmallVector<int64_t, 10> corners{phase.getInt()};
      bool exactBanks =
          banks && banks.size() == 1 + 3 * delays.size() &&
          banks[0] == phase.getInt() &&
          toTicks(banks.asArrayRef().drop_front(), corners) &&
          ArrayRef(corners).slice(1 + phase.getUInt() * ticks.size(),
                                  ticks.size()) == ArrayRef(ticks);
      if (exactBanks)
        sim::set<sim::metadata::VpiPrimitiveDelayCorners>(
            anchor, builder.getDenseI64ArrayAttr(corners));

      auto subtype = source->getAttrOfType<StringAttr>("primitive_name");
      const auto *gate = subtype ? reflection::findVPIBuiltinPrimitive(
                                       std::string_view(subtype.getValue()))
                                 : nullptr;
      if (!enableVPITimingWrites || !gate || gate->value >= 25 ||
          !source->hasAttr("vpi_primitive_enable_delay_writes") ||
          mergedPathDrivers.contains(source) ||
          frozenTimingRules.count(source))
        continue;
      // The delay cells start from the reflected delays, so the actor must
      // schedule with exactly those. The frontend gives a primitive whose
      // delays VPI may write the same delays to schedule with and to reflect
      // (no delay schedules with zero), and only path merging, excluded
      // above, composes them with other delays.
      auto ownDelays = source.getDelayFsAttr();
      if (ownDelays ? ownDelays != delays
                    : delays.asArrayRef() != ArrayRef<int64_t>{0}) {
        source.emitOpError(
            "VPI-writable primitive must schedule with its reflected delays");
        return abort();
      }
      auto actorDrivers = continuousDrivers.find(source);
      if (actorDrivers == continuousDrivers.end())
        continue;
      llvm::DenseMap<Operation *, uint64_t> covered;
      for (const DriverInfo &driver : actorDrivers->second)
        if (!driver.strengthBank || *driver.strengthBank == 0)
          covered[driver.primitiveTerminalSource] += driver.drivenWidth;
      bool complete = true;
      for (Operation *terminal : getChildren(source)) {
        if (!isa<semantic::SVAssignmentExpressionOp>(terminal))
          break;
        auto operands = getChildren(terminal);
        if (operands.empty()) {
          complete = false;
          break;
        }
        auto type = getNormalizedSemanticType(operands.front());
        auto width =
            succeeded(type) ? sim::getPackedWidth(*type) : std::nullopt;
        if (!width || covered.lookup(terminal) != *width) {
          complete = false;
          break;
        }
      }
      if (!complete)
        continue;
      uint32_t policy = (phase.getUInt() + 1)
                        << reflection::timingCheckWritePhaseShift;
      if (exactBanks)
        policy |= reflection::timingCheckWriteAllCorners;
      sim::set<sim::metadata::VpiPrimitiveDelayWritePolicy>(
          anchor, builder.getI32IntegerAttr(policy));
      sim::set<sim::metadata::VpiPrimitiveDelayCodeUnit>(
          anchor, builder.getI64IntegerAttr(unit.id));
      auto actor = primitiveCodeUnits.lookup(unit.id);
      if (!actor) {
        source.emitOpError("primitive delay writer requires an exact actor");
        return abort();
      }
      sim::set<sim::metadata::VpiPrimitiveDelaySource>(
          actor, FlatSymbolRefAttr::get(anchor));
      // A gate without a delay specification has zero delays (IEEE
      // 1800-2023 28.16) and drives plainly, exactly as it would were VPI
      // unable to write them, so it has no cells and the state layout is the
      // one VPI cannot write. Once VPI sets its delays (38.32), the runtime
      // keeps them and moves the code holding the gate to its bytecode, which
      // schedules each output change with them (VPIDelaySiteAttr).
      // A call in a terminal that can run foreign code runs it inside the
      // gate's own evaluation, before its drive: a context import (35.5.3,
      // lrm-2023.txt:64300) or a user-defined system task's calltf (36.8.3,
      // lrm-2023.txt:65055), directly or through the subroutines it calls.
      // Only a call can (11.3.6, lrm-2023.txt:17634 forbids assignments in a
      // gate's expressions). VPI may give the gate delays there, after the
      // runtime has chosen the code that runs the evaluation, so that gate
      // reads its delays from cells at each drive, as a delayed gate does.
      // Any other call can reach VPI only through a value change callback
      // (38.36.1, lrm-2023.txt:74040) on design state it writes: the runtime
      // moves the gate's code to bytecode when such a callback is registered
      // (VPIGateExposureAnalysis).
      if (source.getDelayFs() ||
          preparedCaptures->mayRunForeignCode.contains(source)) {
        auto cells = allocateDelayCells(anchor, unit.source);
        if (failed(cells))
          return abort();
        primitiveDelayCells[unit.id] = *cells;
        // The same inertial site handles initial zero delays and any later
        // change, reading the delays from the cells.
        if (!source.getDelayFs())
          source->setAttr("delay_fs", builder.getDenseI64ArrayAttr({0}));
        continue;
      }
      undelayedWritableGates[unit.id] = FlatSymbolRefAttr::get(anchor);
      // Each output driver of such a gate is a site its bytecode stores
      // name (sim::buildVPIGateSiteTable), and the polarity banks of a
      // conditional gate's output share one inertial component (28.6, 28.16
      // pick the delay from the output's logical transition).
      SmallVector<int64_t> siteDrivers;
      int64_t component = -1;
      for (const DriverInfo &driver : actorDrivers->second) {
        if (driver.descriptor.kind != DescriptorInfo::Kind::Driver) {
          source.emitOpError("VPI-writable gate output is not a net driver");
          return abort();
        }
        if (!driver.strengthBank || *driver.strengthBank == 0)
          ++component;
        siteDrivers.push_back(static_cast<int64_t>(driver.descriptor.id));
        siteDrivers.push_back(component);
      }
      sim::set<sim::metadata::VpiDelaySiteDrivers>(
          anchor, builder.getDenseI64ArrayAttr(siteDrivers));
    }
  }

  if (preserveVPIMethodBindings &&
      failed(materializeProceduralLocals(
          design, preparedUnits, *preparedCaptures, descriptors, builder)))
    return abort();
  if (failed(materializeProceduralExpressionRelations(
          design, preparedUnits, descriptors, assertions, assertionMetadata,
          builder, scopedDeclarations.enumConstants,
          preserveVPIMethodBindings)))
    return abort();
  if (preserveVPIMethodBindings &&
      (failed(materializeVPISpecify(
           design, semanticRoot, descriptors, builder, primitiveAuthoredDelays,
           designPrecisionFs, negativeChecksEnabled, enableVPITimingWrites,
           solvedNegativeCorners)) ||
       failed(materializeVPIAttributes(design, semanticRoot, preparedUnits,
                                       descriptors, builder))))
    return abort();
  // IEEE 1800-2023 38.32: a timing check whose limits VPI may rewrite reads
  // its active limits from cells as well; its coordinator finds them by the
  // check's anchor. The cells start at the anchor's limits, which, like
  // the coordinator's frozen ticks, are the check's limit arguments in
  // design-precision ticks (a writable check is never negative-adjusted).
  llvm::DenseMap<StringAttr, DenseI64ArrayAttr> timingCheckDelayCells;
  if (enableVPITimingWrites) {
    SymbolTableCollection checkSymbols;
    for (const PreparedUnit &unit : preparedUnits.units) {
      auto name = isa<semantic::SVSystemTimingCheckSymbolOp>(unit.source)
                      ? sim::get<sim::metadata::VpiAnchor>(unit.source)
                      : FlatSymbolRefAttr{};
      auto anchor =
          name ? checkSymbols.lookupSymbolIn<sim::SimVPIObjectAnchorOp>(design,
                                                                        name)
               : sim::SimVPIObjectAnchorOp{};
      auto owner = anchor ? sim::getVPIDelayCellOwner(anchor) : std::nullopt;
      if (!owner || owner->kind != TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK)
        continue;
      auto cells = allocateDelayCells(anchor, unit.source);
      if (failed(cells))
        return abort();
      timingCheckDelayCells[anchor.getSymNameAttr()] = *cells;
    }
  }
  for (auto call : runtimeSDFCalls) {
    NamedAttrList table(call.getSdfRuntimeAttr());
    table.set("precision", builder.getI64IntegerAttr(designPrecisionFs));
    table.set("paths", builder.getArrayAttr(sdfCallTargets.lookup(call)));
    call.setSdfRuntimeAttr(table.getDictionary(context));
  }
  auto &unitCaptures = preparedCaptures->descriptors;
  for (auto &[reader, cells] : sdfDelayCaptures)
    llvm::append_range(unitCaptures[reader], cells);
  // Only the image initializes a cell and only VPI writes it, so a cell read
  // orders no unit after another.
  for (auto &[reader, cells] : delayCellCaptures)
    llvm::append_range(unitCaptures[reader], cells);
  auto &unitReadCaptures = preparedCaptures->readDescriptors;
  auto &unitWrittenCaptures = preparedCaptures->writtenDescriptors;
  auto &unitLocals = preparedCaptures->locals;
  auto &unitConstants = preparedCaptures->constants;
  auto &observerLocalCaptures = preparedCaptures->observerLocals;
  auto &observerValueCaptures = preparedCaptures->observerValues;
  auto &observerReadLocals = preparedCaptures->observerReadLocals;
  auto &indirectRefTasks = preparedCaptures->indirectRefTasks;
  auto &mayPublishSchedulerState = preparedCaptures->mayPublishSchedulerState;

  // A clocking-event primary and iff are evaluated synchronously at the
  // publication that affects their dependency set (IEEE 1800-2023 9.4.2.3).
  // The v1 runtime commits all affected primary histories before it invokes a
  // sampler, but it intentionally does not snapshot arbitrary state across a
  // reentrant publication from within one of these event evaluators. Admit
  // direct calls when the capture analysis proves their entire call tree
  // read-only; diagnose calls that can publish scheduler-visible state. This
  // restriction can be lifted in place once event evaluation itself becomes
  // a resumable transaction.
  llvm::DenseMap<Operation *, bool> eventCallMayPublishCache;
  llvm::DenseSet<Operation *> activeEventCalls;
  std::function<bool(Operation *)> eventCallMayPublish =
      [&](Operation *source) -> bool {
    if (!source)
      return true;
    if (auto found = eventCallMayPublishCache.find(source);
        found != eventCallMayPublishCache.end())
      return found->second;
    if (!activeEventCalls.insert(source).second)
      return true;
    bool mayPublish = mayPublishSchedulerState.contains(source);
    source->walk([&](semantic::SVCallExpressionOp call) {
      if (mayPublish)
        return;
      if (call.getIsSystemCall()) {
        // Real conversion functions only reinterpret or convert their input.
        // Nested calls are still visited, so an effectful actual is rejected.
        mayPublish =
            !llvm::StringSwitch<bool>(call.getCalleeName())
                 .Cases({"$itor", "$rtoi", "$bitstoreal", "$realtobits",
                         "$bitstoshortreal", "$shortrealtobits"},
                        true)
                 .Default(false);
        return;
      }
      Operation *target = resolveDirectCallee(call);
      auto subroutine =
          dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(target);
      if (!subroutine || getOwningClass(subroutine) ||
          subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task ||
          (subroutine.getIsDpiImport().value_or(false) &&
           !subroutine.getIsPure().value_or(false)) ||
          eventCallMayPublish(target))
        mayPublish = true;
    });
    activeEventCalls.erase(source);
    eventCallMayPublishCache[source] = mayPublish;
    return mayPublish;
  };
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    if (covergroup.getCoverageEventKind() !=
        semantic::SVCoverageEventKind::Clocking)
      return;
    for (Operation *child : getChildren(covergroup)) {
      SmallVector<Operation *> controls;
      if (isa<semantic::SVSignalEventControlOp>(child))
        controls.push_back(child);
      else if (isa<semantic::SVEventListControlOp>(child))
        llvm::append_range(controls, getChildren(child));
      else
        continue;
      for (Operation *control : controls)
        for (Operation *expression : getChildren(control))
          if (eventCallMayPublish(expression)) {
            emitError(getSemanticLocation(expression))
                << "covergroup clocking-event primary and iff calls must be "
                   "transitively read-only with statically materializable "
                   "dependencies; this expression may write, publish "
                   "scheduler-visible state, or read through a method "
                   "receiver";
            invalid = true;
          }
      break;
    }
  });
  if (invalid)
    return abort();

  llvm::DenseMap<uint64_t, Operation *> timingConditions;
  semanticRoot->walk([&](Operation *nested) {
    auto nodeID = nested->getAttrOfType<IntegerAttr>("node_id");
    if (nodeID && sim::has<sim::metadata::Observer>(nested))
      timingConditions.try_emplace(nodeID.getValue().getZExtValue(), nested);
  });

  for (PreparedUnit &unit : units) {
    auto rules =
        unit.source->getAttrOfType<ArrayAttr>("talos.timing_path_rules");
    if (!rules)
      continue;
    llvm::StringSet<> existingCaptures;
    for (const auto &capture : unitCaptures[unit.source])
      existingCaptures.insert(capture.first);
    for (auto rule : rules.getAsRange<sim::TimingPathRuleAttr>()) {
      sim::TimingPathEdgeAttr edge = rule.getEdge();
      if (edge)
        for (auto input : rule.getInputs().getAsRange<StringAttr>()) {
          auto found = descriptors.find(input.getValue());
          if (found == descriptors.end()) {
            emitError(getSemanticLocation(unit.source))
                << "edge-sensitive timing path source no longer resolves";
            invalid = true;
            continue;
          }
          if (existingCaptures.insert(input.getValue()).second)
            unitCaptures[unit.source].push_back(
                {input.getValue().str(), found->second});
          unitReadCaptures[unit.source].insert(input.getValue());
        }
      if (edge)
        for (StringAttr state : {edge.getPending(), edge.getEpoch()}) {
          auto found = descriptors.find(state.getValue());
          if (found == descriptors.end()) {
            emitError(getSemanticLocation(unit.source))
                << "edge-sensitive timing path qualification state no longer "
                   "resolves";
            invalid = true;
            continue;
          }
          if (existingCaptures.insert(state.getValue()).second)
            unitCaptures[unit.source].push_back(
                {state.getValue().str(), found->second});
          unitWrittenCaptures[unit.source].insert(state.getValue());
        }
      for (auto snapshot : rule.getSnapshots().getAsRange<StringAttr>()) {
        auto found = descriptors.find(snapshot.getValue());
        if (found == descriptors.end()) {
          emitError(getSemanticLocation(unit.source))
              << "timing path snapshot no longer resolves";
          invalid = true;
          continue;
        }
        if (existingCaptures.insert(snapshot.getValue()).second)
          unitCaptures[unit.source].push_back(
              {snapshot.getValue().str(), found->second});
      }
      sim::TimingPathConditionAttr pathCondition = rule.getCondition();
      std::optional<uint64_t> conditionNode =
          pathCondition ? pathCondition.getNode() : std::nullopt;
      if (!conditionNode)
        continue;
      auto condition = timingConditions.find(*conditionNode);
      if (condition == timingConditions.end()) {
        emitError(getSemanticLocation(unit.source))
            << "timing path condition evaluator no longer resolves";
        invalid = true;
        continue;
      }
      condition->second->setAttr("talos.timing_path_condition_truth",
                                 builder.getUnitAttr());
      if (!observerLocalCaptures[condition->second].empty() ||
          !observerValueCaptures[condition->second].empty()) {
        emitError(getSemanticLocation(condition->second))
            << "specify path condition cannot capture an automatic local";
        invalid = true;
        continue;
      }
      for (const auto &capture : unitCaptures[condition->second])
        if (existingCaptures.insert(capture.first).second)
          unitCaptures[unit.source].push_back(capture);
    }
  }

  // Computed procedural controls monitor the declared Clause 30 source in
  // their already-outlined event-primary observer. Add monitor state as
  // captures only; snapshot/pending/condition captures are deliberately not
  // observer dependencies, so their writes cannot recursively activate the
  // observer or make condition-only changes look like source events.
  for (PreparedUnit &unit : units) {
    if (unit.entryKind != sim::EntryKind::Observer)
      continue;
    auto rules = unit.source->getAttrOfType<ArrayAttr>(
        "talos.timing_path_monitor_rules");
    if (!rules)
      continue;
    llvm::StringSet<> existingCaptures;
    for (const auto &capture : unitCaptures[unit.source])
      existingCaptures.insert(capture.first);
    auto addCapture = [&](StringAttr path, bool dependency) {
      auto found = path ? descriptors.find(path.getValue()) : descriptors.end();
      if (!path || found == descriptors.end()) {
        invalid = true;
        return;
      }
      if (existingCaptures.insert(path.getValue()).second)
        unitCaptures[unit.source].push_back(
            {path.getValue().str(), found->second});
      if (dependency)
        unitReadCaptures[unit.source].insert(path.getValue());
      else
        unitWrittenCaptures[unit.source].insert(path.getValue());
    };
    for (auto rule : rules.getAsRange<sim::TimingPathMonitorAttr>()) {
      for (auto [input, snapshot] :
           llvm::zip(rule.getInputs().getAsRange<StringAttr>(),
                     rule.getSnapshots().getAsRange<StringAttr>())) {
        addCapture(input, true);
        addCapture(snapshot, false);
      }
      addCapture(rule.getEdge().getPending(), false);
      addCapture(rule.getEdge().getEpoch(), false);
      sim::TimingPathConditionAttr pathCondition = rule.getCondition();
      std::optional<uint64_t> conditionNode =
          pathCondition ? pathCondition.getNode() : std::nullopt;
      if (!conditionNode)
        continue;
      auto condition = timingConditions.find(*conditionNode);
      if (condition == timingConditions.end()) {
        emitError(getSemanticLocation(unit.source))
            << "derived procedural path condition no longer resolves";
        invalid = true;
        continue;
      }
      condition->second->setAttr("talos.timing_path_condition_truth",
                                 builder.getUnitAttr());
      if (!observerLocalCaptures[condition->second].empty() ||
          !observerValueCaptures[condition->second].empty()) {
        emitError(getSemanticLocation(condition->second))
            << "specify path condition cannot capture an automatic local";
        invalid = true;
        continue;
      }
      for (const auto &capture : unitCaptures[condition->second])
        if (existingCaptures.insert(capture.first).second)
          unitCaptures[unit.source].push_back(capture);
    }
  }
  if (invalid)
    return abort();

  auto usesContextStorage = [&](Operation *source, const auto &capture) {
    return preparedCaptures->contextStorageSources.contains(source) &&
           isContextResolvableStorage(capture.second);
  };
  // The capture sets are final from here on. A callee has many call sites:
  // build each of its sorted path lists once.
  auto sortedPaths = [&](const llvm::StringSet<> &set) {
    SmallVector<StringRef> paths;
    for (const auto &entry : set)
      paths.push_back(entry.getKey());
    llvm::sort(paths);
    SmallVector<Attribute> attributes;
    attributes.reserve(paths.size());
    for (StringRef path : paths)
      attributes.push_back(builder.getStringAttr(path));
    return builder.getArrayAttr(attributes);
  };
  llvm::DenseMap<Operation *, ArrayAttr> readCaptureCache, writtenCaptureCache,
      calleeCaptureCache;
  auto readCaptureAttributes = [&](Operation *source) {
    ArrayAttr &cached = readCaptureCache[source];
    if (!cached)
      cached = sortedPaths(unitReadCaptures[source]);
    return cached;
  };
  auto writtenCaptureAttributes = [&](Operation *source) {
    ArrayAttr &cached = writtenCaptureCache[source];
    if (!cached)
      cached = sortedPaths(unitWrittenCaptures[source]);
    return cached;
  };
  // The callee captures a caller provides: those not resolved through the
  // context.
  auto calleeCaptureAttributes = [&](Operation *source) {
    ArrayAttr &cached = calleeCaptureCache[source];
    if (cached)
      return cached;
    SmallVector<Attribute> captures;
    for (const auto &capture : unitCaptures[source])
      if (!usesContextStorage(source, capture))
        captures.push_back(builder.getStringAttr(capture.first));
    cached = builder.getArrayAttr(captures);
    return cached;
  };

  for (PreparedUnit &unit : units) {
    if (unit.entryKind != sim::EntryKind::Observer)
      continue;
    SmallVector<Attribute> captures;
    SmallVector<Attribute> dependencies;
    for (auto &capture : unitCaptures[unit.source]) {
      captures.push_back(builder.getStringAttr(capture.first));
      if (unitReadCaptures[unit.source].contains(capture.first))
        dependencies.push_back(builder.getStringAttr(capture.first));
    }
    for (const PreparedLocal &local : observerLocalCaptures[unit.source]) {
      captures.push_back(builder.getStringAttr(local.path));
      if (observerReadLocals[unit.source].contains(local.path))
        dependencies.push_back(builder.getStringAttr(local.path));
    }
    for (const PreparedLocal &value : observerValueCaptures[unit.source])
      captures.push_back(builder.getStringAttr(value.path));
    sim::set<sim::metadata::ObserverCaptures>(unit.source,
                                              builder.getArrayAttr(captures));
    sim::set<sim::metadata::ObserverDependencies>(
        unit.source, builder.getArrayAttr(dependencies));
  }

  // Resolve the condition-node identities only after capture analysis has
  // frozen each outlined evaluator ABI. Copy that immutable ABI into the
  // driver rule so per-unit lowering needs no semantic-tree lookup.
  // Records the outlined evaluator of an `if` path condition.
  auto freezeTimingCondition = [&](PreparedUnit &unit,
                                   sim::TimingPathConditionAttr condition)
      -> FailureOr<sim::TimingPathConditionAttr> {
    if (!condition || !condition.getNode())
      return condition;
    auto found = timingConditions.find(*condition.getNode());
    auto evaluator = found == timingConditions.end()
                         ? FlatSymbolRefAttr{}
                         : sim::get<sim::metadata::Observer>(found->second);
    auto captures =
        found == timingConditions.end()
            ? ArrayAttr{}
            : sim::get<sim::metadata::ObserverCaptures>(found->second);
    if (!evaluator || !captures) {
      emitError(getSemanticLocation(unit.source))
          << "timing path condition has no frozen evaluator ABI";
      return failure();
    }
    return sim::TimingPathConditionAttr::get(
        context, condition.getKind(), condition.getGroup(), condition.getNode(),
        evaluator, captures);
  };
  for (PreparedUnit &unit : units) {
    SmallVector<Attribute> frozen;
    if (auto rules =
            unit.source->getAttrOfType<ArrayAttr>("talos.timing_path_rules")) {
      for (auto rule : rules.getAsRange<sim::TimingPathRuleAttr>()) {
        FailureOr<sim::TimingPathConditionAttr> condition =
            freezeTimingCondition(unit, rule.getCondition());
        if (failed(condition)) {
          invalid = true;
          break;
        }
        frozen.push_back(rule.withCondition(*condition));
      }
      if (!invalid)
        unit.source->setAttr("talos.timing_path_rules",
                             builder.getArrayAttr(frozen));
    }
    frozen.clear();
    if (auto rules = unit.source->getAttrOfType<ArrayAttr>(
            "talos.timing_path_monitor_rules")) {
      for (auto rule : rules.getAsRange<sim::TimingPathMonitorAttr>()) {
        FailureOr<sim::TimingPathConditionAttr> condition =
            freezeTimingCondition(unit, rule.getCondition());
        if (failed(condition)) {
          invalid = true;
          break;
        }
        frozen.push_back(rule.withCondition(*condition));
      }
      if (!invalid)
        unit.source->setAttr("talos.timing_path_monitor_rules",
                             builder.getArrayAttr(frozen));
    }
  }
  if (invalid)
    return abort();

  auto freezeRandomizeHookCaptures =
      [&](semantic::SVCallExpressionOp call) -> LogicalResult {
    // Records the captures and reads of `hook`'s source subroutine.
    auto freeze =
        [&](sim::RandomizeHookAttr hook) -> FailureOr<sim::RandomizeHookAttr> {
      if (!hook)
        return hook;
      auto found = semanticSymbols.find(hook.getSource().getLeafReference());
      if (found == semanticSymbols.end()) {
        emitError(getSemanticLocation(call))
            << "randomization hook source no longer resolves";
        return failure();
      }
      return sim::RandomizeHookAttr::get(context, hook.getCallee(),
                                         hook.getOwner(), hook.getSource(),
                                         calleeCaptureAttributes(found->second),
                                         readCaptureAttributes(found->second));
    };
    if (auto pre = sim::get<sim::metadata::RandomPreHook>(call)) {
      FailureOr<sim::RandomizeHookAttr> frozen = freeze(pre);
      if (failed(frozen))
        return failure();
      sim::set<sim::metadata::RandomPreHook>(call, *frozen);
    }
    if (auto post = sim::get<sim::metadata::RandomPostHook>(call)) {
      FailureOr<sim::RandomizeHookAttr> frozen = freeze(post);
      if (failed(frozen))
        return failure();
      sim::set<sim::metadata::RandomPostHook>(call, *frozen);
    }
    auto nestedHooks = sim::get<sim::metadata::RandomNestedHooks>(call);
    if (!nestedHooks)
      return success();
    SmallVector<Attribute> frozenHooks;
    for (auto hooks : nestedHooks.getAsRange<sim::RandomNestedHooksAttr>()) {
      FailureOr<sim::RandomizeHookAttr> pre = freeze(hooks.getPre());
      FailureOr<sim::RandomizeHookAttr> post = freeze(hooks.getPost());
      if (failed(pre) || failed(post))
        return failure();
      frozenHooks.push_back(sim::RandomNestedHooksAttr::get(
          context, hooks.getObject(), *pre, *post));
    }
    sim::set<sim::metadata::RandomNestedHooks>(
        call, builder.getArrayAttr(frozenHooks));
    return success();
  };

  llvm::SetVector<Attribute> retainedCoverageSymbols;
  auto freezeCallContract = [&](semantic::SVCallExpressionOp call) {
    // Virtual-interface calls are frozen while the original semantic tree is
    // still intact.  Clones inherit this contract and must not try to resolve
    // the (by then potentially erased) semantic callees again.
    if (sim::has<sim::metadata::VirtualInterfaceCallees>(call))
      return;
    if (freezeRandModeContract(call))
      return;
    if (freezeConstraintModeContract(call))
      return;
    if (freezeObjectRandomDispatch(call))
      return;
    if (freezeRandomizeContract(call)) {
      if (failed(freezeRandomizeHookCaptures(call)))
        invalid = true;
      return;
    }
    SmallVector<const PreparedVirtualInterfaceCallee *> virtualTargets =
        preparedUnits.resolveVirtualInterfaceCallees(call);
    llvm::sort(virtualTargets, [&](const auto *lhs, const auto *rhs) {
      return preparedUnits.declarations.lookup(lhs->dispatchSource)
                 .getScopeId() <
             preparedUnits.declarations.lookup(rhs->dispatchSource)
                 .getScopeId();
    });
    Operation *targetSource = resolveDirectCallee(call);
    if (!targetSource && !virtualTargets.empty())
      targetSource = virtualTargets.front()->source;
    if (!targetSource)
      return;
    auto target = directCalleeNames.find(targetSource);
    assert(target != directCalleeNames.end() &&
           "resolved direct callee has no frozen symbol");
    sim::set<sim::metadata::Callee>(
        call, FlatSymbolRefAttr::get(context, target->second));
    // Calls nested in a covergroup plan are not executable until constructor
    // and sample helpers are materialized by LowerUnit. Keep their code units
    // visible to the early SymbolDCE through a normal symbol-use attribute on
    // the always-live root. A design-level pass removes this transient
    // inventory after LowerUnit replaces the semantic calls with executable
    // simulation.call ops.
    bool coverageCall =
        bool(call->getParentOfType<semantic::SVCovergroupTypeOp>());
    if (coverageCall)
      retainedCoverageSymbols.insert(
          FlatSymbolRefAttr::get(context, target->second));
    if (auto targetSubroutine =
            dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
        targetSubroutine && getOwningClass(targetSubroutine) &&
        !targetSubroutine.getIsStatic().value_or(false)) {
      sim::mark<sim::metadata::ClassInstance>(call);
      // In `super.member.method()`, Slang carries the super qualifier onto
      // the outer call even though the selected member is the receiver. Only
      // a call without an explicit receiver is a direct super-method call.
      bool directSuperDispatch =
          call.getIsSuperClass() && !call.getHasThisClass();
      if (directSuperDispatch)
        sim::mark<sim::metadata::ClassSuper>(call);
      if (targetSubroutine.getIsVirtual().value_or(false) &&
          !directSuperDispatch)
        sim::mark<sim::metadata::ClassVirtual>(call);
      if (FlatSymbolRefAttr method =
              classMethodSymbols.lookup(targetSubroutine)) {
        sim::set<sim::metadata::ClassMethod>(call, method);
        if (coverageCall)
          retainedCoverageSymbols.insert(method);
        if (targetSubroutine.getIsVirtual().value_or(false)) {
          sim::set<sim::metadata::ClassSlot>(
              call, builder.getI64IntegerAttr(
                        virtualMethodSlots.lookup(targetSubroutine)));
          sim::set<sim::metadata::ClassSignature>(
              call, builder.getI64IntegerAttr(
                        virtualMethodSignatures.lookup(targetSubroutine)));
        }
      }
    } else if (auto targetSubroutine =
                   dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
               targetSubroutine && getOwningClass(targetSubroutine) &&
               targetSubroutine.getIsStatic().value_or(false) &&
               call.getHasThisClass()) {
      sim::mark<sim::metadata::StaticClassReceiver>(call);
    }
    bool dpiTarget = false;
    if (auto subroutine =
            dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
        subroutine && subroutine.getIsDpiImport().value_or(false)) {
      dpiTarget = true;
      StringAttr cIdentifier = subroutine.getDpiCIdentifierAttr();
      dpi::set<dpi::ImportId>(call, builder.getI32IntegerAttr(getStableDPIID(
                                        cIdentifier.getValue())));
      dpi::set<dpi::CIdentifier>(call, cIdentifier);
      dpi::set<dpi::ScopeId>(
          call, builder.getI64IntegerAttr(scopes.lookupDPIScope(targetSource)));
      if (subroutine.getIsPure().value_or(false))
        dpi::mark<dpi::Pure>(call);
      if (subroutine.getIsDpiContext().value_or(false))
        dpi::mark<dpi::Context>(call);
      if (subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task)
        dpi::mark<dpi::Task>(call);
    }
    if (auto subroutine =
            dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
        subroutine && !subroutine.getIsDpiImport().value_or(false) &&
        subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task)
      sim::mark<sim::metadata::IsTask>(call);
    sim::set<sim::metadata::CalleeCaptures>(
        call, calleeCaptureAttributes(targetSource));
    sim::set<sim::metadata::CalleeReadCaptures>(
        call, readCaptureAttributes(targetSource));
    sim::set<sim::metadata::CalleeWrittenCaptures>(
        call, writtenCaptureAttributes(targetSource));
    if (!virtualTargets.empty()) {
      SmallVector<Attribute> candidates;
      for (const PreparedVirtualInterfaceCallee *record : virtualTargets) {
        Operation *candidate = record->source;
        candidates.push_back(sim::VirtualInterfaceCalleeAttr::get(
            context,
            preparedUnits.declarations.lookup(record->dispatchSource)
                .getScopeId(),
            FlatSymbolRefAttr::get(context,
                                   directCalleeNames.lookup(candidate)),
            calleeCaptureAttributes(candidate),
            readCaptureAttributes(candidate),
            writtenCaptureAttributes(candidate)));
      }
      sim::set<sim::metadata::VirtualInterfaceCallees>(
          call, builder.getArrayAttr(candidates));
    }
    SmallVector<Attribute> formals;
    for (Operation *targetChild : getChildren(targetSource)) {
      auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(targetChild);
      if (!formal)
        continue;
      FailureOr<Type> formalType = getNormalizedSemanticType(formal);
      if (failed(formalType)) {
        invalid = true;
        continue;
      }
      std::optional<Type> semanticType = formal.getSemanticType();
      Type dpiSemanticType;
      if (dpiTarget && semanticType) {
        // Validate the C ABI here; unit lowering derives it from the type.
        if (failed(getDPIABIKind(*semanticType, getSemanticLocation(formal)))) {
          invalid = true;
          continue;
        }
        dpiSemanticType = *semanticType;
      }
      formals.push_back(sim::CalleeFormalAttr::get(
          context, getFormalDirection(formal.getDirection()), *formalType,
          semanticType && isSignedSemanticType(*semanticType),
          formal.getDirection() == semantic::SVArgumentDirection::Ref &&
              indirectRefTasks.contains(targetSource),
          isStaticFormal(formal), dpiSemanticType));
    }
    sim::set<sim::metadata::CalleeFormals>(call, builder.getArrayAttr(formals));
  };

  // Freeze virtual dispatch before materializing code units can erase their
  // semantic source operations.  The complete candidate set, ABI, and capture
  // paths are immutable attributes copied along with every later call clone.
  semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
    if (!preparedUnits.resolveVirtualInterfaceCallees(call).empty())
      freezeCallContract(call);
  });

  // Manual sampling lowers coverpoint and guard expressions directly from
  // their semantic declarations. Freeze ordinary call contracts in those
  // expressions as well: unlike calls cloned into a prepared code unit, they
  // have no later unit walk that would otherwise attach their callee ABI.
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    covergroup->walk(
        [&](semantic::SVCallExpressionOp call) { freezeCallContract(call); });
  });

  // Computed automatic-sampling expressions are outlined before their
  // detached sampler exists. Retain those observer code units through the
  // early SymbolDCE by attaching ordinary symbol uses to the always-live root;
  // the materialization pass removes this transient inventory after it emits
  // the actual observer.bind operations.
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    covergroup->walk([&](Operation *nested) {
      auto evaluator = sim::get<sim::metadata::Observer>(nested);
      if (evaluator)
        retainedCoverageSymbols.insert(evaluator);
    });
  });

  auto constructorSourceFor = [](semantic::SVClassTypeOp classType) {
    for (Operation *child : getChildren(classType)) {
      semantic::SVSubroutineSymbolOp method = getClassMethod(child);
      if (method && method.getIsConstructor().value_or(false))
        return method;
    }
    return semantic::SVSubroutineSymbolOp{};
  };
  auto constructorSymbolFor =
      [&](semantic::SVClassTypeOp classType) -> FlatSymbolRefAttr {
    if (FlatSymbolRefAttr implicit =
            implicitConstructorSymbols.lookup(classType))
      return implicit;
    semantic::SVSubroutineSymbolOp method = constructorSourceFor(classType);
    auto found =
        method ? directCalleeNames.find(method) : directCalleeNames.end();
    return found == directCalleeNames.end()
               ? FlatSymbolRefAttr{}
               : FlatSymbolRefAttr::get(context, found->second);
  };
  auto constructorCaptureSourceFor =
      [&](semantic::SVClassTypeOp classType) -> Operation * {
    if (semantic::SVSubroutineSymbolOp method = constructorSourceFor(classType))
      return method;
    return implicitConstructorSymbols.count(classType)
               ? classType.getOperation()
               : nullptr;
  };
  auto constructedClassFor = [&](semantic::SVNewClassExpressionOp construct)
      -> semantic::SVClassTypeOp {
    if (construct.getIsSuperClass()) {
      auto owner = construct->getParentOfType<semantic::SVClassTypeOp>();
      if (!owner || !owner.getBaseClass())
        return {};
      auto handle = dyn_cast<semantic::ClassHandleType>(*owner.getBaseClass());
      auto found =
          handle
              ? semanticClasses.find(handle.getClassName().getLeafReference())
              : semanticClasses.end();
      return found == semanticClasses.end() ? semantic::SVClassTypeOp{}
                                            : found->second;
    }
    auto type = construct->getAttrOfType<TypeAttr>("semantic_type");
    auto handle = type ? dyn_cast<semantic::ClassHandleType>(type.getValue())
                       : semantic::ClassHandleType{};
    auto found =
        handle ? semanticClasses.find(handle.getClassName().getLeafReference())
               : semanticClasses.end();
    return found == semanticClasses.end() ? semantic::SVClassTypeOp{}
                                          : found->second;
  };

  // A synthesized constructor has no semantic call operation on which to
  // freeze its capture ABI. Attach the immutable path inventory directly to
  // each new-class expression before its enclosing code unit is cloned.
  semanticRoot->walk([&](semantic::SVNewClassExpressionOp construct) {
    semantic::SVClassTypeOp classType = constructedClassFor(construct);
    Operation *source =
        classType ? constructorCaptureSourceFor(classType) : nullptr;
    if (!source)
      return;
    sim::set<sim::metadata::CalleeCaptures>(construct,
                                            calleeCaptureAttributes(source));
    sim::set<sim::metadata::CalleeReadCaptures>(construct,
                                                readCaptureAttributes(source));
  });

  // Most executable subroutines have exactly one frozen implementation. Move
  // their statement bodies into that implementation instead of cloning the
  // fully annotated semantic tree and retaining a second copy until final
  // cleanup. Keep cloning sources that also contain observer or fork units,
  // sources shared by multiple prepared units, and constructors whose bodies
  // can still supply default arguments to derived constructors later in this
  // loop.
  llvm::DenseMap<Operation *, unsigned> sourceUseCounts;
  llvm::SmallPtrSet<Operation *, 32> unitSources;
  llvm::SmallPtrSet<Operation *, 32> sourcesWithNestedUnits;
  // Definition references may use the frontend's flat elaborated spelling.
  // Inventory fallback names once, not with a whole-module walk for every
  // executable unit. Cache exact nearest-symbol lookup per instance as well.
  llvm::StringMap<bool> programDefinitionsByName;
  llvm::DenseMap<Operation *, bool> programInstances;
  module.walk([&](semantic::SVDefinitionSymbolOp definition) {
    bool program =
        definition.getDefinitionKind() == semantic::SVDefinitionKind::Program;
    // IEEE 1800-2023 24.3: a program declared inside a module is a program
    // too; its instance names it by its hierarchical path, not its name.
    for (StringRef key : {StringRef("name"), StringRef("hierarchical_name")})
      if (auto name = definition->getAttrOfType<StringAttr>(key))
        programDefinitionsByName[name.getValue()] = program;
  });
  for (PreparedUnit &unit : units) {
    ++sourceUseCounts[unit.source];
    unitSources.insert(unit.source);
  }
  for (PreparedUnit &unit : units)
    for (Operation *parent = unit.source->getParentOp(); parent;
         parent = parent->getParentOp())
      if (unitSources.contains(parent))
        sourcesWithNestedUnits.insert(parent);

  for (PreparedUnit &unit : units) {
    auto captures = unitCaptures.lookup(unit.source);
    auto locals = unitLocals.lookup(unit.source);
    auto constants = unitConstants.lookup(unit.source);
    auto observerLocals = observerLocalCaptures.lookup(unit.source);
    auto observerValues = observerValueCaptures.lookup(unit.source);
    SmallVector<Type> copyOutResultTypes;
    bool instanceClassMethod = false;
    Type classThisType;
    StringRef classThisPath;
    std::optional<unsigned> observerThisArgument;
    if (auto subroutine =
            dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source)) {
      auto owner = getOwningClass(subroutine);
      instanceClassMethod = owner && !subroutine.getIsStatic().value_or(false);
      if (instanceClassMethod) {
        FailureOr<Type> normalized = getNormalizedSemanticType(owner);
        std::optional<StringRef> path = subroutine.getThisVariablePath();
        bool pure = subroutine.getIsPure().value_or(false);
        if (failed(normalized) || (!path && !pure)) {
          emitError(getSemanticLocation(subroutine))
              << "instance method has no resolved this binding";
          invalid = true;
        } else {
          classThisType = *normalized;
          // Pure prototypes have no executable body and therefore no
          // elaborated `this` variable. They still need the same canonical
          // receiver position in their frozen virtual-method signature.
          classThisPath = path.value_or("__talos_pure_this");
        }
      }
    }

    // A continuous assignment may read its own target. Keep the ordinary net
    // bindings for reads and add role-specific driver bindings for each
    // syntactic net sink.
    if (auto found = continuousDrivers.find(unit.source);
        found != continuousDrivers.end())
      for (const DriverInfo &driver : found->second)
        captures.push_back({driver.path, driver.descriptor});

    SmallVector<Type> inputs{sim::ContextType::get(context)};
    SmallVector<DictionaryAttr> argAttrs{
        captureMetadata(builder, sim::CaptureKind::Context)};
    SmallVector<Attribute> bindings;
    for (const auto &capture : captures) {
      if (usesContextStorage(unit.source, capture)) {
        Type storageType = sim::RefType::get(context, capture.second.type);
        bindings.push_back(sim::DescriptorBindingAttr::get(
            context, builder.getStringAttr(capture.first), capture.second.id,
            storageType));
        continue;
      }
      sim::CaptureKind captureKind = sim::CaptureKind::Storage;
      Type handleType;
      switch (capture.second.kind) {
      case DescriptorInfo::Kind::Storage:
        captureKind = sim::CaptureKind::Storage;
        handleType = sim::RefType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Net:
        captureKind = sim::CaptureKind::Net;
        handleType = sim::NetType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Driver:
        captureKind = sim::CaptureKind::Driver;
        handleType = sim::DriverType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Event:
        captureKind = sim::CaptureKind::Event;
        handleType = sim::EventType::get(context);
        break;
      }
      unsigned argument = inputs.size();
      inputs.push_back(handleType);
      DictionaryAttr metadata =
          captureMetadata(builder, captureKind, capture.second.id);
      SmallVector<NamedAttribute> metadataAttrs(metadata.begin(),
                                                metadata.end());
      const DriverInfo *plannedDriver = nullptr;
      if (capture.second.kind == DescriptorInfo::Kind::Driver)
        if (auto found = continuousDrivers.find(unit.source);
            found != continuousDrivers.end())
          if (auto planned = llvm::find_if(found->second,
                                           [&](const DriverInfo &driver) {
                                             return driver.descriptor.id ==
                                                    capture.second.id;
                                           });
              planned != found->second.end())
            plannedDriver = &*planned;
      if (plannedDriver && plannedDriver->strengthBank)
        metadataAttrs.push_back(sim::named<sim::metadata::StrengthDriverBank>(
            builder.getI32IntegerAttr(*plannedDriver->strengthBank)));
      if (capture.second.kind == DescriptorInfo::Kind::Driver &&
          capture.second.delayedNet)
        metadataAttrs.push_back(
            sim::named<sim::metadata::DelayedNet>(builder.getUnitAttr()));
      if (capture.second.rootType &&
          (capture.second.viewOffset != 0 ||
           capture.second.rootType != capture.second.type)) {
        metadataAttrs.push_back(sim::named<sim::metadata::DescriptorRootType>(
            TypeAttr::get(capture.second.rootType)));
        metadataAttrs.push_back(sim::named<sim::metadata::DescriptorLow>(
            builder.getI64IntegerAttr(capture.second.viewOffset)));
        if (!capture.second.viewIndices.empty())
          metadataAttrs.push_back(sim::named<sim::metadata::DescriptorIndices>(
              builder.getDenseI64ArrayAttr(capture.second.viewIndices)));
        if (capture.second.aggregateViewType)
          metadataAttrs.push_back(
              sim::named<sim::metadata::DescriptorAggregateType>(
                  TypeAttr::get(capture.second.aggregateViewType)));
        if (capture.second.packedViewOffset != 0 ||
            capture.second.aggregateViewType != capture.second.type)
          metadataAttrs.push_back(
              sim::named<sim::metadata::DescriptorPackedLow>(
                  builder.getI64IntegerAttr(capture.second.packedViewOffset)));
      }
      argAttrs.push_back(builder.getDictionaryAttr(metadataAttrs));
      IntegerAttr lvalueNode =
          plannedDriver && plannedDriver->nodeId
              ? builder.getI64IntegerAttr(*plannedDriver->nodeId)
              : IntegerAttr{};
      bindings.push_back(sim::ArgumentBindingAttr::get(
          context, builder.getStringAttr(capture.first), argument,
          plannedDriver ? sim::UnitArgumentKind::LValueOnly
                        : sim::UnitArgumentKind::Direct,
          /*copyOut=*/false, lvalueNode, /*copyIn=*/true));
    }
    for (const PreparedLocal &local : locals) {
      auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
      bool isReturn =
          subroutine && subroutine.getReturnVariablePath() == local.path;
      bindings.push_back(sim::LocalBindingAttr::get(
          context, builder.getStringAttr(local.path), local.type,
          local.automatic, local.patternVariable, isReturn,
          local.source ? sim::get<sim::metadata::VpiLocal>(local.source)
                       : FlatSymbolRefAttr{}));
    }
    for (const PreparedConstant &constant : constants)
      bindings.push_back(sim::ConstantBindingAttr::get(
          context, builder.getStringAttr(constant.path), constant.value));

    for (const PreparedLocal &local : observerLocals) {
      unsigned argument = inputs.size();
      inputs.push_back(
          local.argumentRef
              ? Type(sim::ArgumentRefType::get(context, local.type))
          : local.net ? Type(sim::NetType::get(context, local.type))
                      : Type(sim::RefType::get(context, local.type)));
      argAttrs.push_back(captureMetadata(builder, sim::CaptureKind::Value));
      bindings.push_back(sim::ArgumentBindingAttr::get(
          context, builder.getStringAttr(local.path), argument,
          sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
          /*copyIn=*/true));
    }
    for (const PreparedLocal &value : observerValues) {
      unsigned argument = inputs.size();
      inputs.push_back(value.type);
      argAttrs.push_back(captureMetadata(builder, sim::CaptureKind::Value));
      bindings.push_back(sim::ArgumentBindingAttr::get(
          context, builder.getStringAttr(value.path), argument,
          sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
          /*copyIn=*/true));
      observerThisArgument = argument;
    }

    // Subroutine formals precede non-local captures in the public contract.
    // Function output and inout formals use copy-out results. Task copy-out
    // destinations are hidden reference arguments retained by the activation.
    // Only explicit ref formals otherwise preserve caller aliasing.
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        subroutine && (unit.entryKind == sim::EntryKind::Function ||
                       unit.entryKind == sim::EntryKind::Task)) {
      bool dpiImport = subroutine.getIsDpiImport().value_or(false);
      bool dpiExport = subroutine.getDpiExportCIdentifierAttr() != nullptr;
      bool dpiSubroutine = dpiImport || dpiExport;
      bool directTask = unit.entryKind == sim::EntryKind::Task;
      bool reflectsFormals =
          !directTask &&
          subroutine
              .walk([](semantic::SVCallExpressionOp call) {
                return call.getIsUserSystemTask() ? WalkResult::interrupt()
                                                  : WalkResult::advance();
              })
              .wasInterrupted();
      SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
      for (Operation *child : getChildren(unit.source))
        if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
          formals.push_back(formal);
      if (instanceClassMethod || !formals.empty()) {
        SmallVector<Type> reordered{inputs.front()};
        SmallVector<DictionaryAttr> reorderedAttrs{argAttrs.front()};
        SmallVector<Attribute> formalBindings;
        if (instanceClassMethod) {
          unsigned argument = reordered.size();
          reordered.push_back(classThisType);
          reorderedAttrs.push_back(
              captureMetadata(builder, sim::CaptureKind::Formal));
          formalBindings.push_back(sim::ArgumentBindingAttr::get(
              context, builder.getStringAttr(classThisPath), argument,
              sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
              /*copyIn=*/true));
        }
        for (semantic::SVFormalArgumentSymbolOp formal : formals) {
          if (dpiSubroutine) {
            std::optional<Type> semanticType = formal.getSemanticType();
            if (!semanticType ||
                failed(getDPIABIKind(*semanticType,
                                     getSemanticLocation(formal)))) {
              invalid = true;
              continue;
            }
          }
          FailureOr<Type> type = getNormalizedSemanticType(formal);
          if (failed(type)) {
            invalid = true;
            continue;
          }
          semantic::SVArgumentDirection direction = formal.getDirection();
          if (dpiSubroutine &&
              direction == semantic::SVArgumentDirection::Ref) {
            emitError(getSemanticLocation(formal))
                << "DPI ref formals are not supported; use input, output, or "
                   "inout";
            invalid = true;
            continue;
          }
          bool isRef = direction == semantic::SVArgumentDirection::Ref;
          bool indirectRef = indirectRefTasks.contains(unit.source);
          Type argumentType =
              isRef ? (directTask && !instanceClassMethod && !indirectRef
                           ? Type(sim::RefType::get(context, *type))
                           : Type(sim::ArgumentRefType::get(context, *type)))
                    : *type;
          unsigned argument = reordered.size();
          reordered.push_back(argumentType);
          reorderedAttrs.push_back(
              captureMetadata(builder, sim::CaptureKind::Formal));
          // Value formals are callee-local variables. Inputs copy in, outputs
          // and inouts copy out, and mem2reg removes the allocation whenever
          // the local does not escape. Only `ref` preserves caller aliasing.
          bool copyOut = direction == semantic::SVArgumentDirection::Out ||
                         direction == semantic::SVArgumentDirection::InOut;
          // IEEE 1800-2017 13.5.1 copies an input or inout formal in at the
          // call; 13.5.2 only copies an output formal out at the return. The
          // difference shows in a static subroutine, whose formal is a static
          // variable (13.3.1) holding what the last call left in it.
          bool copyIn = direction != semantic::SVArgumentDirection::Out;
          if (copyOut && !directTask)
            copyOutResultTypes.push_back(*type);
          formalBindings.push_back(sim::ArgumentBindingAttr::get(
              context, builder.getStringAttr(getHierarchyName(formal)),
              argument,
              isRef ? sim::UnitArgumentKind::Direct
                    : sim::UnitArgumentKind::FormalLocal,
              copyOut, IntegerAttr{}, copyIn,
              isRef ? FlatSymbolRefAttr{}
                    : sim::get<sim::metadata::VpiLocal>(formal)));
          if (reflectsFormals && isStaticFormal(formal)) {
            auto storage = descriptors.find(getHierarchyName(formal));
            if (storage != descriptors.end() &&
                isContextResolvableStorage(storage->second))
              formalBindings.push_back(sim::DescriptorBindingAttr::get(
                  context, builder.getStringAttr(getHierarchyName(formal)),
                  storage->second.id, sim::RefType::get(context, *type)));
          }
          if (directTask && copyOut) {
            unsigned destinationArgument = reordered.size();
            reordered.push_back(sim::RefType::get(context, *type));
            reorderedAttrs.push_back(
                captureMetadata(builder, sim::CaptureKind::Formal));
            formalBindings.push_back(sim::ArgumentBindingAttr::get(
                context, builder.getStringAttr(getHierarchyName(formal)),
                destinationArgument, sim::UnitArgumentKind::CopyOutDestination,
                /*copyOut=*/false, IntegerAttr{}, /*copyIn=*/true));
          }
        }
        unsigned offset = reordered.size() - 1;
        reordered.append(inputs.begin() + 1, inputs.end());
        reorderedAttrs.append(argAttrs.begin() + 1, argAttrs.end());
        for (Attribute binding : bindings) {
          if (instanceClassMethod) {
            StringRef path =
                TypeSwitch<Attribute, StringRef>(binding)
                    .Case<sim::ArgumentBindingAttr, sim::LocalBindingAttr,
                          sim::ConstantBindingAttr>(
                        [](auto value) { return value.getPath().getValue(); })
                    .Default([](Attribute) { return StringRef{}; });
            if (path == classThisPath)
              continue;
          }
          auto argument = dyn_cast<sim::ArgumentBindingAttr>(binding);
          if (!argument) {
            formalBindings.push_back(binding);
            continue;
          }
          formalBindings.push_back(sim::ArgumentBindingAttr::get(
              context, argument.getPath(), argument.getArgument() + offset,
              argument.getKind(), argument.getCopyOut(),
              argument.getLvalueNode(), argument.getCopyIn(),
              argument.getVpiLocal()));
        }
        inputs = std::move(reordered);
        argAttrs = std::move(reorderedAttrs);
        bindings = std::move(formalBindings);
      }
    }

    if (invalid)
      continue;
    SmallVector<Type> results;
    bool isVoidFunction = false;
    if (unit.entryKind == sim::EntryKind::Function) {
      auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
      if (!subroutine) {
        if (!isa<semantic::SVVariableSymbolOp,
                 semantic::SVClassPropertySymbolOp>(unit.source)) {
          emitError(getSemanticLocation(unit.source))
              << "synthetic zero-time function has an unsupported source";
          invalid = true;
        } else {
          isVoidFunction = true;
        }
      } else {
        bool dpiImport = subroutine.getIsDpiImport().value_or(false);
        bool dpiExport = subroutine.getDpiExportCIdentifierAttr() != nullptr;
        if (subroutine.getSubroutineKind() ==
                semantic::SVSubroutineKind::Function &&
            !subroutine.getIsConstructor().value_or(false)) {
          std::optional<SymbolRefAttr> returnSymbol =
              subroutine.getReturnVariableSymbol();
          FailureOr<Type> resultType = failure();
          Type semanticResultType;
          if (returnSymbol) {
            auto symbol =
                semanticSymbols.find(returnSymbol->getLeafReference());
            if (symbol == semanticSymbols.end()) {
              emitError(getSemanticLocation(unit.source))
                  << "function return variable does not resolve";
              invalid = true;
              continue;
            }
            resultType = getNormalizedSemanticType(symbol->second);
            if (auto attr =
                    symbol->second->getAttrOfType<TypeAttr>("semantic_type"))
              semanticResultType = attr.getValue();
          } else {
            auto semanticType =
                unit.source->getAttrOfType<TypeAttr>("semantic_type");
            auto subroutineType = semanticType
                                      ? dyn_cast<semantic::SubroutineType>(
                                            semanticType.getValue())
                                      : semantic::SubroutineType{};
            auto signature =
                subroutineType
                    ? dyn_cast<FunctionType>(subroutineType.getSignature())
                    : FunctionType{};
            if (!signature || signature.getNumResults() != 1) {
              emitError(getSemanticLocation(unit.source))
                  << (dpiImport
                          ? "DPI function has no resolved return signature"
                          : "function is missing its elaborated return "
                            "variable "
                            "and resolved return signature");
              invalid = true;
              continue;
            }
            semanticResultType = signature.getResult(0);
            if (!isa<semantic::VoidType>(semanticResultType))
              resultType = normalizeSemanticType(
                  semanticResultType, getSemanticLocation(unit.source), module);
          }
          bool voidResult =
              isa_and_nonnull<semantic::VoidType>(semanticResultType);
          isVoidFunction = voidResult;
          if (!voidResult && failed(resultType)) {
            invalid = true;
            continue;
          }
          if ((dpiImport || dpiExport) && !voidResult &&
              (!semanticResultType ||
               failed(getDPIABIKind(semanticResultType,
                                    getSemanticLocation(unit.source))))) {
            invalid = true;
            continue;
          }
          if (!voidResult)
            results.push_back(*resultType);
        }
      }
    } else if (unit.entryKind == sim::EntryKind::Observer) {
      Type resultType;
      if (unit.observerResult == ObserverResult::Truth ||
          unit.observerResult == ObserverResult::Event) {
        resultType = builder.getI1Type();
      } else if (unit.observerResult == ObserverResult::NetDelay) {
        resultType = builder.getIntegerType(3 * 64);
      } else if (auto coerced = sim::get<sim::metadata::ObserverCoercedType>(
                     unit.source)) {
        resultType = coerced.getValue();
      } else {
        FailureOr<Type> normalized = getNormalizedSemanticType(unit.source);
        if (failed(normalized)) {
          invalid = true;
          continue;
        }
        resultType = isa<FloatType>(*normalized)
                         ? *normalized
                         : sim::getPackedScalarType(*normalized);
        if (!resultType) {
          emitError(getSemanticLocation(unit.source))
              << "observer expression does not have a packed scalar result";
          invalid = true;
          continue;
        }
      }
      results.push_back(resultType);
    }
    llvm::append_range(results, copyOutResultTypes);
    FunctionType type = FunctionType::get(context, inputs, results);
    NamedAttribute bindingAttr =
        sim::named<sim::metadata::Bindings>(builder.getArrayAttr(bindings));
    uint64_t timeUnitFs = designPrecisionFs;
    uint64_t timePrecisionFs = designPrecisionFs;
    uint64_t scopeID = getScopeId(unit.source);
    if (scopeID < scopes.declarations.size()) {
      sim::SimScopeDeclOp scope = scopes.declarations[scopeID];
      timeUnitFs = scope->getAttrOfType<IntegerAttr>("dpi_unit_femtoseconds")
                       .getValue()
                       .getZExtValue();
      timePrecisionFs =
          scope->getAttrOfType<IntegerAttr>("dpi_precision_femtoseconds")
              .getValue()
              .getZExtValue();
    }
    if (auto attr = unit.source->getAttrOfType<IntegerAttr>("time_unit_fs")) {
      std::optional<uint64_t> value = getUnsigned64(attr);
      if (!value) {
        emitError(getSemanticLocation(unit.source))
            << "code unit time scale does not fit an unsigned 64-bit value";
        invalid = true;
        continue;
      }
      timeUnitFs = *value;
    }
    if (auto attr =
            unit.source->getAttrOfType<IntegerAttr>("time_precision_fs")) {
      std::optional<uint64_t> value = getUnsigned64(attr);
      if (!value) {
        emitError(getSemanticLocation(unit.source))
            << "code unit time precision does not fit an unsigned 64-bit "
               "value";
        invalid = true;
        continue;
      }
      timePrecisionFs = *value;
    }
    if (timeUnitFs < designPrecisionFs || timeUnitFs % designPrecisionFs != 0) {
      emitError(getSemanticLocation(unit.source))
          << "code unit time scale is incompatible with design precision";
      invalid = true;
      continue;
    }
    NamedAttribute delayScaleAttr = sim::named<sim::metadata::DelayScale>(
        builder.getI64IntegerAttr(timeUnitFs / designPrecisionFs));
    NamedAttribute delayQuantumAttr = sim::named<sim::metadata::DelayQuantum>(
        builder.getI64IntegerAttr(timePrecisionFs / designPrecisionFs));
    SmallVector<NamedAttribute> functionAttrs{
        bindingAttr, delayScaleAttr, delayQuantumAttr,
        builder.getNamedAttr("code_unit_id",
                             builder.getI64IntegerAttr(unit.id))};
    if (auto cells = sdfDelayCells.lookup(unit.source))
      functionAttrs.push_back(sim::named<sim::metadata::SdfDelayCells>(cells));
    if (auto cells = primitiveDelayCells.lookup(unit.id))
      functionAttrs.push_back(sim::named<sim::metadata::VpiDelayCells>(cells));
    if (auto gate = undelayedWritableGates.lookup(unit.id))
      functionAttrs.push_back(
          sim::named<sim::metadata::VpiPrimitiveDelaySource>(gate));
    if (isa<semantic::SVSystemTimingCheckSymbolOp>(unit.source)) {
      // Only a check whose anchor VPI may write has cells.
      if (auto anchor = sim::get<sim::metadata::VpiAnchor>(unit.source))
        if (auto cells = timingCheckDelayCells.lookup(anchor.getAttr())) {
          functionAttrs.push_back(sim::named<sim::metadata::VpiAnchor>(anchor));
          functionAttrs.push_back(
              sim::named<sim::metadata::VpiDelayCells>(cells));
        }
      auto times = unit.source->getAttrOfType<DenseI64ArrayAttr>(
          "timing_check_arg_time_fs");
      auto isTime = unit.source->getAttrOfType<DenseI64ArrayAttr>(
          "timing_check_arg_is_time");
      if (!times || !isTime || times.size() != isTime.size()) {
        emitError(getSemanticLocation(unit.source))
            << "basic timing check has no frozen time ABI";
        invalid = true;
        continue;
      }
      SmallVector<int64_t> ticks;
      if (auto adjusted =
              sim::get<sim::metadata::TimingAdjustedTicks>(unit.source)) {
        ticks.assign(times.size(), 0);
        if (adjusted.size() != 2 || ticks.size() <= 3) {
          emitError(getSemanticLocation(unit.source))
              << "negative timing check has a malformed adjusted tick ABI";
          invalid = true;
        } else {
          ticks[2] = adjusted[0];
          ticks[3] = adjusted[1];
        }
      } else {
        ticks.reserve(times.size());
        for (auto [value, time] :
             llvm::zip_equal(times.asArrayRef(), isTime.asArrayRef())) {
          if (time && value % static_cast<int64_t>(designPrecisionFs) != 0) {
            emitError(getSemanticLocation(unit.source))
                << "basic timing-check limit is incompatible with design "
                   "precision";
            invalid = true;
            break;
          }
          ticks.push_back(time ? value / static_cast<int64_t>(designPrecisionFs)
                               : 0);
        }
      }
      if (invalid)
        continue;
      functionAttrs.push_back(sim::named<sim::metadata::TimingCheckArgTicks>(
          builder.getDenseI64ArrayAttr(ticks)));
      functionAttrs.push_back(sim::named<sim::metadata::TimingCheckCoordinator>(
          builder.getUnitAttr()));
      for (StringRef name :
           {"timing_check_kind", "timing_check_arg_expression_children",
            "timing_check_arg_condition_children",
            "timing_check_arg_effective_edges"}) {
        Attribute value = unit.source->getAttr(name);
        if (!value) {
          emitError(getSemanticLocation(unit.source))
              << "basic timing check is missing '" << name << "'";
          invalid = true;
          break;
        }
        functionAttrs.push_back(builder.getNamedAttr(name, value));
      }
      if (invalid)
        continue;
      for (StringRef name : std::initializer_list<StringRef>{
               "timing_check_arg_condition_predicates",
               "timing_check_role_conditions",
               "timing_check_event_based", "timing_check_remain_active",
               sim::metadata::TimingDelayedStorageIds::getNameStr(),
               sim::metadata::TimingDelayedSourceDelays::getNameStr(),
               sim::metadata::NegativeTimingAdjusted::getNameStr()})
        if (Attribute value = unit.source->getAttr(name))
          functionAttrs.push_back(builder.getNamedAttr(name, value));
      auto timingKind =
          unit.source->getAttrOfType<IntegerAttr>("timing_check_kind");
      auto eventBased =
          unit.source->getAttrOfType<BoolAttr>("timing_check_event_based");
      if (timingKind &&
          (timingKind.getInt() == 8 || timingKind.getInt() == 9) &&
          (!eventBased || !eventBased.getValue())) {
        // IEEE 1800-2017 31.4.2/.3 require the timer state machine whenever
        // event_based_flag can select zero.  An absent frozen attribute may
        // be backed by the semantic argument child and is therefore timer-
        // capable; inventory its one cold helper before actor lowering.
        if (nextStorageId == UINT64_MAX) {
          emitError(getSemanticLocation(unit.source))
              << "timer timing check exceeds the storage descriptor space";
          invalid = true;
          continue;
        }
        uint64_t timerStorageID = nextStorageId++;
        std::string hierarchy =
            (Twine("__talos_timing_timer_") + Twine(unit.id)).str();
        sim::SimStorageDeclOp::create(
            builder, getSemanticLocation(unit.source), timerStorageID, scopeID,
            builder.getI1Type(), sim::Lifetime::Design,
            builder.getStringAttr(hierarchy),
            builder.getStringAttr("timing-check timer deadline"),
            schedule::ComputeObservabilityKindAttr{},
            sim::VPITypeSemanticsAttr{});
        functionAttrs.push_back(sim::named<sim::metadata::TimingTimerStorage>(
            builder.getI64IntegerAttr(timerStorageID)));
      }
    }
    Operation *delayOwner = unit.observerResult == ObserverResult::NetDelay
                                ? unit.source->getParentOp()
                                : unit.source;
    if (auto mode = sim::get<sim::metadata::RuntimePropagationUnitDelay>(
            delayOwner))
      functionAttrs.push_back(
          sim::named<sim::metadata::RuntimePropagationUnitDelay>(mode));
    if (auto net = dyn_cast<semantic::SVNetSymbolOp>(delayOwner);
        unit.observerResult == ObserverResult::NetDelay &&
        net && net.getNetKind() == semantic::SVNetKind::TriReg)
      functionAttrs.push_back(sim::named<sim::metadata::RuntimeChargeDecay>(
          builder.getBoolAttr(!getNetInitializerExpressions(net).empty())));
    if (auto delays =
            unit.source->getAttrOfType<DenseI64ArrayAttr>("delay_fs")) {
      if (delays.empty() || delays.size() > 3) {
        emitError(getSemanticLocation(unit.source))
            << "propagation delay must contain one to three values";
        invalid = true;
        continue;
      }
      SmallVector<int64_t, 3> ticks;
      bool delayInvalid = false;
      for (int64_t femtoseconds : delays.asArrayRef()) {
        if (femtoseconds < 0 ||
            static_cast<uint64_t>(femtoseconds) % designPrecisionFs != 0) {
          emitError(getSemanticLocation(unit.source))
              << "propagation delay is incompatible with design precision";
          invalid = true;
          delayInvalid = true;
          break;
        }
        ticks.push_back(static_cast<int64_t>(
            static_cast<uint64_t>(femtoseconds) / designPrecisionFs));
      }
      if (delayInvalid)
        continue;
      functionAttrs.push_back(sim::named<sim::metadata::PropagationDelays>(
          builder.getDenseI64ArrayAttr(ticks)));
    }
    if (auto udp = unit.source->getAttrOfType<DictionaryAttr>(
            udpSemanticMetadataAttrName)) {
      sim::UdpAttr declaration = getUdpDeclaration(udp);
      if (!declaration) {
        emitError(getSemanticLocation(unit.source))
            << "malformed frozen UDP declaration metadata";
        invalid = true;
        continue;
      }
      functionAttrs.push_back(
          sim::named<sim::metadata::UdpMetadata>(declaration));
    }
    if (auto rules =
            unit.source->getAttrOfType<ArrayAttr>("talos.timing_path_rules")) {
      // Delays and pulse limits are whole design precision ticks.
      auto toTicks = [&](DenseI64ArrayAttr femtoseconds) -> DenseI64ArrayAttr {
        SmallVector<int64_t, 12> ticks;
        for (int64_t value : femtoseconds.asArrayRef()) {
          if (value < 0 ||
              static_cast<uint64_t>(value) % designPrecisionFs != 0)
            return {};
          ticks.push_back(static_cast<int64_t>(static_cast<uint64_t>(value) /
                                               designPrecisionFs));
        }
        return builder.getDenseI64ArrayAttr(ticks);
      };
      SmallVector<Attribute> tickRules;
      bool rulesInvalid = false;
      for (auto rule : rules.getAsRange<sim::TimingPathRuleAttr>()) {
        DenseI64ArrayAttr delays = toTicks(rule.getDelays());
        DenseI64ArrayAttr reject = rule.getPulseReject()
                                       ? toTicks(rule.getPulseReject())
                                       : DenseI64ArrayAttr{};
        DenseI64ArrayAttr error = rule.getPulseError()
                                      ? toTicks(rule.getPulseError())
                                      : DenseI64ArrayAttr{};
        if (!delays || !reject || !error ||
            llvm::any_of(llvm::zip(reject.asArrayRef(), error.asArrayRef()),
                         [](auto pair) {
                           return std::get<1>(pair) < std::get<0>(pair);
                         })) {
          rulesInvalid = true;
          break;
        }
        tickRules.push_back(rule.withDelays(delays, reject, error));
      }
      if (rulesInvalid) {
        emitError(getSemanticLocation(unit.source))
            << "timing path delay is incompatible with design precision";
        invalid = true;
        continue;
      }
      functionAttrs.push_back(sim::named<sim::metadata::TimingPathRules>(
          builder.getArrayAttr(tickRules)));
    }
    if (auto monitorRules = unit.source->getAttrOfType<ArrayAttr>(
            "talos.timing_path_monitor_rules"))
      functionAttrs.push_back(
          sim::named<sim::metadata::TimingPathMonitorRules>(monitorRules));
    if (instanceClassMethod)
      functionAttrs.push_back(sim::named<sim::metadata::ThisArgument>(
          builder.getI32IntegerAttr(1)));
    else if (observerThisArgument)
      functionAttrs.push_back(sim::named<sim::metadata::ThisArgument>(
          builder.getI32IntegerAttr(*observerThisArgument)));
    if (isVoidFunction)
      functionAttrs.push_back(
          sim::named<sim::metadata::VoidFunction>(builder.getUnitAttr()));
    // A static function's return variable is captured as design storage rather
    // than bound as an activation-local, so name it for the return lowering.
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source))
      if (std::optional<StringRef> path = subroutine.getReturnVariablePath())
        functionAttrs.push_back(sim::named<sim::metadata::ReturnVariablePath>(
            builder.getStringAttr(*path)));
    if (isa<semantic::SVClassPropertySymbolOp>(unit.source))
      functionAttrs.push_back(
          sim::named<sim::metadata::StaticInitializer>(builder.getUnitAttr()));
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        subroutine && subroutine.getIsConstructor().value_or(false))
      functionAttrs.push_back(
          sim::named<sim::metadata::Constructor>(builder.getUnitAttr()));
    if (unit.entryKind == sim::EntryKind::Observer)
      functionAttrs.push_back(
          sim::named<sim::metadata::ObserverResult>(builder.getI32IntegerAttr(
              static_cast<uint32_t>(unit.observerResult))));
    if (::talos::schedule::has<::talos::schedule::Field::OverrideEvaluator>(
            unit.source))
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::OverrideEvaluator>(
              builder.getUnitAttr()));
    if (unit.entryKind == sim::EntryKind::Observer) {
      std::optional<unsigned> width =
          results.empty()
              ? std::nullopt
              : analysis::getSimulationStorageBitWidth(results.front());
      if (!width) {
        emitError(getSemanticLocation(unit.source))
            << "observer result width is not fixed";
        invalid = true;
        continue;
      }
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::ObserverWidth>(
              builder.getI32IntegerAttr(*width)));
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::ObserverFourState>(
              builder.getBoolAttr(isa<sim::LogicType>(results.front()))));
    }
    if (auto subroutine =
            dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source)) {
      bool dpiImport = subroutine.getIsDpiImport().value_or(false);
      StringAttr dpiExport = subroutine.getDpiExportCIdentifierAttr();
      if (dpiImport || dpiExport) {
        FailureOr<PreparedDPISignature> signature =
            prepareDPISignature(subroutine, builder);
        if (failed(signature)) {
          invalid = true;
          continue;
        }
        StringAttr cIdentifier =
            dpiImport ? subroutine.getDpiCIdentifierAttr() : dpiExport;
        UnitAttr marker = builder.getUnitAttr();
        NamedAttribute role = dpiImport ? dpi::named<dpi::Import>(marker)
                                        : dpi::named<dpi::Export>(marker);
        IntegerAttr scopeID =
            builder.getI64IntegerAttr(scopes.lookupDPIScope(unit.source));
        IntegerAttr logicalInputs =
            builder.getI32IntegerAttr(signature->logicalInputs);
        functionAttrs.push_back(role);
        functionAttrs.push_back(dpi::named<dpi::CIdentifier>(cIdentifier));
        functionAttrs.push_back(dpi::named<dpi::ScopeId>(scopeID));
        functionAttrs.push_back(
            dpi::named<dpi::ABISignature>(signature->entries));
        functionAttrs.push_back(
            dpi::named<dpi::AggregateLayouts>(signature->aggregateLayouts));
        functionAttrs.push_back(dpi::named<dpi::LogicalInputs>(logicalInputs));
        sim::SimCodeUnitDeclOp declaration =
            codeUnitDeclarations.lookup(unit.source);
        declaration->setAttr(role.getName(), marker);
        dpi::set<dpi::CIdentifier>(declaration, cIdentifier);
        dpi::set<dpi::ABISignature>(declaration, signature->entries);
        dpi::set<dpi::AggregateLayouts>(declaration,
                                        signature->aggregateLayouts);
        dpi::set<dpi::LogicalInputs>(declaration, logicalInputs);
        if (!dpiImport)
          dpi::set<dpi::ScopeId>(declaration, scopeID);
        if (dpiImport) {
          IntegerAttr importID = builder.getI32IntegerAttr(
              getStableDPIID(subroutine.getDpiCIdentifierAttr().getValue()));
          functionAttrs.push_back(dpi::named<dpi::ImportId>(importID));
          dpi::set<dpi::ImportId>(declaration, importID);
          if (subroutine.getSubroutineKind() ==
              semantic::SVSubroutineKind::Task) {
            dpi::mark<dpi::Task>(declaration);
            functionAttrs.push_back(dpi::named<dpi::Task>(marker));
          }
          if (subroutine.getIsPure().value_or(false))
            functionAttrs.push_back(dpi::named<dpi::Pure>(marker));
          if (subroutine.getIsDpiContext().value_or(false))
            functionAttrs.push_back(dpi::named<dpi::Context>(marker));
        } else {
          dpi::mark<dpi::HasExports>(module);
          IntegerAttr exportID =
              builder.getI32IntegerAttr(getStableDPIID(dpiExport.getValue()));
          functionAttrs.push_back(dpi::named<dpi::ExportId>(exportID));
          dpi::set<dpi::ExportId>(declaration, exportID);
        }
      }
    }
    if (isa<semantic::SVPortConnectionOp>(unit.source))
      functionAttrs.push_back(
          builder.getNamedAttr("internal", builder.getUnitAttr()));
    if (auto primitive =
            unit.source->getAttrOfType<StringAttr>("primitive_name"))
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::PrimitiveName>(
              primitive));
    if (auto passSwitchIds =
            sim::get<sim::metadata::PassSwitchIds>(unit.source))
      functionAttrs.push_back(
          sim::named<sim::metadata::PassSwitchIds>(passSwitchIds));
    if (auto mosTopologyIds =
            sim::get<sim::metadata::MosTopologyIds>(unit.source))
      functionAttrs.push_back(
          sim::named<sim::metadata::MosTopologyIds>(mosTopologyIds));
    if (sim::has<sim::metadata::SequenceEndpointEvent>(unit.source)) {
      functionAttrs.push_back(
          sim::named<sim::metadata::SequenceEndpointMonitor>(
              builder.getUnitAttr()));
      functionAttrs.push_back(sim::named<sim::metadata::SequenceEndpointPath>(
          builder.getStringAttr(getHierarchyName(unit.source))));
    }
    bool clockingEventMonitor =
        isa<semantic::SVClockingBlockSymbolOp>(unit.source) &&
        (unit.source->hasAttr(clockingEventMonitorRequiredAttrName) ||
         unit.source->hasAttr(clockingEventListAttrName));
    bool timingCheckCoordinator =
        isa<semantic::SVSystemTimingCheckSymbolOp>(unit.source);
    if (clockingEventMonitor) {
      functionAttrs.push_back(sim::named<sim::metadata::ClockingEventMonitor>(
          builder.getUnitAttr()));
      functionAttrs.push_back(
          sim::named<sim::metadata::ClockingEventMonitorPath>(
              builder.getStringAttr(getHierarchyName(unit.source))));
    }
    StringRef hierarchy = isa<semantic::SVPortConnectionOp>(unit.source)
                              ? getHierarchyName(unit.source->getParentOp())
                              : getHierarchyName(unit.source);
    if (!hierarchy.empty())
      functionAttrs.push_back(sim::named<sim::metadata::HierarchicalName>(
          builder.getStringAttr(hierarchy)));
    if (unit.entryKind == sim::EntryKind::Task)
      if (auto targetID = sim::get<sim::metadata::ControlTargetId>(unit.source))
        functionAttrs.push_back(
            sim::named<sim::metadata::ControlTargetId>(targetID));
    if (auto targetID = cov::get<cov::BlockEventTargetId>(unit.source))
      functionAttrs.push_back(cov::named<cov::BlockEventTargetId>(targetID));
    // Clocking inputs must be sampled before program-domain Reactive work.
    // Keep the shared event-list monitor in the design domain even when the
    // clocking block is declared lexically inside a program.
    // A checker's solve has to precede the Observed region and the checker's
    // Reactive processes wherever the checker is instantiated (17.7.2, 17.7.3).
    // IEEE 1800-2023 23.3.3, 24.3.2: a program's input port is a continuous
    // assignment from the design object it connects, made by the design.
    // Only the program-driven side of a port updates in the reactive region
    // set, so an input copy settles in the active set, before program code.
    bool designDrivenPort = unit.entryKind == sim::EntryKind::PortInput ||
                            unit.entryKind == sim::EntryKind::PortInitialize;
    bool programCodeUnit =
        !clockingEventMonitor && !designDrivenPort &&
        !unit.source->hasAttr("talos.free_solve_process") &&
        isProgramCodeUnit(unit.source, programDefinitionsByName,
                          programInstances);
    bool invariantAssertionMonitor = false;
    if (programCodeUnit && unit.entryKind == sim::EntryKind::Always)
      unit.source->walk([&](semantic::SVConcurrentAssertionStatementOp) {
        invariantAssertionMonitor = true;
        return WalkResult::interrupt();
      });
    // IEEE 1800-2017 24.3.1 gives concurrent assertions invariant scheduling
    // in program and design code: their monitor samples in Preponed and
    // evaluates in Observed. The frontend represents a static assertion item
    // as a synthetic always code unit; it is not a program process and must
    // not participate in program completion accounting. Its action actor is
    // separately scheduled in Reactive by concurrent-assertion lowering.
    bool programDomain = programCodeUnit && !invariantAssertionMonitor;
    bool programProceduralRoot = unit.entryKind == sim::EntryKind::Initial ||
                                 unit.entryKind == sim::EntryKind::Always ||
                                 unit.entryKind == sim::EntryKind::AlwaysComb ||
                                 unit.entryKind == sim::EntryKind::AlwaysFF ||
                                 unit.entryKind == sim::EntryKind::AlwaysLatch;
    if (programDomain && programProceduralRoot && !hierarchy.empty())
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::ProgramOwnerId>(
              builder.getI64IntegerAttr(stableCodeUnitID(hierarchy))));
    // Final procedures are held in the runtime's end-of-simulation phase; the
    // compute graph independently places their executable fragment in its
    // postponed plan.  Their process ABI home must remain Active even when the
    // declaration belongs to a program block.  Encoding a program final as a
    // Reactive-home final is rejected by both native and bytecode scheduling
    // because no ordinary reactive work may be introduced during finalization.
    bool finalProcedure = unit.entryKind == sim::EntryKind::Final;
    // IEEE 1800-2023 17.7.3 schedules checker procedures and continuous
    // assignments in Reactive, so their nonblocking updates commit in Re-NBA.
    // Plain `always` is illegal in a checker (17.5): an Always unit there is
    // the frontend's static assertion monitor, whose concurrent assertions
    // keep invariant scheduling. Checker code is not program code and takes
    // no part in program completion.
    bool checkerProcess =
        unit.source
            ->getParentOfType<semantic::SVCheckerInstanceBodySymbolOp>() &&
        (unit.entryKind == sim::EntryKind::Initial ||
         unit.entryKind == sim::EntryKind::AlwaysComb ||
         unit.entryKind == sim::EntryKind::AlwaysFF ||
         unit.entryKind == sim::EntryKind::AlwaysLatch ||
         unit.entryKind == sim::EntryKind::Continuous);
    if (checkerProcess)
      functionAttrs.push_back(
          sim::named<sim::metadata::CheckerProcedure>(builder.getUnitAttr()));
    // IEEE 1800-2017 31.4.1 defines simultaneous timing-check transitions by
    // simulation time, not by an individual scheduler producer wave. Observed
    // remains the coordinator's ABI home and legal notifier-publication region;
    // numeric-lookahead checks carry a slot_final wait marker that the
    // scheduler admits only after Reactive/Re-Inactive/Re-NBA quiesce.
    sim::EventRegion homeRegion =
        timingCheckCoordinator      ? sim::EventRegion::Observed
        : invariantAssertionMonitor ? sim::EventRegion::Observed
        : (programDomain && !finalProcedure) || checkerProcess
            ? sim::EventRegion::Reactive
            : sim::EventRegion::Active;
    functionAttrs.push_back(builder.getNamedAttr(
        "home_region", sim::EventRegionAttr::get(context, homeRegion)));
    functionAttrs.push_back(builder.getNamedAttr(
        "domain", sim::ExecutionDomainAttr::get(
                      context, programDomain ? sim::ExecutionDomain::Program
                                             : sim::ExecutionDomain::Design)));
    if (preserveVPIFrames &&
        (isa<semantic::SVProceduralBlockSymbolOp>(unit.source) ||
         isa<semantic::SVSubroutineSymbolOp>(unit.source)))
      functionAttrs.push_back(
          sim::named<sim::metadata::VpiFrameInstrumentation>(
              builder.getUnitAttr()));
    unit.function = sim::SimFuncOp::create(
        builder, getSemanticLocation(unit.source), unit.symbol, type,
        unit.entryKind, functionAttrs, argAttrs);
    SymbolTable::setSymbolVisibility(
        unit.function, unit.source->hasAttr("dpi_export_c_identifier")
                           ? SymbolTable::Visibility::Nested
                           : SymbolTable::Visibility::Private);

    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        subroutine && subroutine.getIsDpiImport().value_or(false)) {
      unit.function.getBody().getBlocks().clear();
      continue;
    }

    OpBuilder bodyBuilder =
        OpBuilder::atBlockEnd(&unit.function.getBody().front());
    auto lookupCaptureArgument = [&](StringRef path) -> Value {
      auto frozenBindings = sim::get<sim::metadata::Bindings>(unit.function);
      if (!frozenBindings)
        return {};
      for (Attribute attribute : frozenBindings) {
        auto binding = dyn_cast<sim::ArgumentBindingAttr>(attribute);
        if (binding && binding.getKind() == sim::UnitArgumentKind::Direct &&
            binding.getPath().getValue() == path)
          return unit.function.getBody().front().getArgument(
              binding.getArgument());
      }
      return {};
    };
    if (unit.entryKind == sim::EntryKind::Observer ||
        isa<semantic::SVPortConnectionOp>(unit.source)) {
      bodyBuilder.clone(*unit.source);
    } else if (isa<semantic::SVVariableSymbolOp,
                   semantic::SVClassPropertySymbolOp>(unit.source)) {
      SmallVector<Operation *> initializer = getChildren(unit.source);
      auto memberOrdinals = unit.source->getAttrOfType<DenseI64ArrayAttr>(
          "talos.aggregate_member_initializer_ordinals");
      if (memberOrdinals &&
          initializer.size() != static_cast<size_t>(memberOrdinals.size())) {
        emitError(getSemanticLocation(unit.source))
            << "aggregate member initializer metadata has "
            << memberOrdinals.size() << " ordinals but " << initializer.size()
            << " expressions";
        invalid = true;
      } else if (memberOrdinals) {
        for (auto [expression, ordinal] :
             llvm::zip_equal(initializer, memberOrdinals.asArrayRef())) {
          Operation *cloned = bodyBuilder.clone(*expression);
          sim::set<sim::metadata::InitializeStatic>(
              cloned, builder.getStringAttr(getHierarchyName(unit.source)));
          sim::set<sim::metadata::InitializeSubelement>(
              cloned, builder.getI64IntegerAttr(ordinal));
        }
      } else if (initializer.size() != 1) {
        emitError(getSemanticLocation(unit.source))
            << "design initializer must have one expression";
        invalid = true;
      } else {
        Operation *cloned = bodyBuilder.clone(*initializer.front());
        sim::set<sim::metadata::InitializeStatic>(
            cloned, builder.getStringAttr(getHierarchyName(unit.source)));
      }
    } else if (isa<semantic::SVNetSymbolOp>(unit.source)) {
      SmallVector<Operation *> initializer =
          getNetInitializerExpressions(unit.source);
      if (initializer.size() != 1) {
        emitError(getSemanticLocation(unit.source))
            << "net initializer must have one expression";
        invalid = true;
      } else {
        Operation *cloned = bodyBuilder.clone(*initializer.front());
        sim::set<sim::metadata::InitializeNet>(
            cloned, builder.getStringAttr(getHierarchyName(unit.source)));
        if (Operation *delay = getRuntimePropagationDelay(unit.source))
          bodyBuilder.clone(*delay);
      }
    } else {
      auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
      auto owner =
          subroutine ? getOwningClass(subroutine) : semantic::SVClassTypeOp{};
      auto clonePropertyInitializers = [&](OpBuilder &initializerBuilder) {
        if (!owner)
          return;
        Value receiver = unit.function.getBody().front().getArgument(1);
        for (Operation *member : getChildren(owner)) {
          auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
          if (!property ||
              property.getLifetime() == semantic::SVVariableLifetime::Static ||
              classes.covergroupFieldStorageTypes.count(property))
            continue;
          SmallVector<Operation *> initializer = getChildren(property);
          if (initializer.empty()) {
            FailureOr<Type> type = getNormalizedSemanticType(property);
            FlatSymbolRefAttr field = classFieldSymbols.lookup(property);
            if (succeeded(type) && field) {
              Value value = createDefaultValue(
                  initializerBuilder, getSemanticLocation(property), *type);
              if (!value) {
                emitError(getSemanticLocation(property))
                    << "class property has no default initialization value";
                invalid = true;
                continue;
              }
              auto receiverType =
                  cast<sim::ClassHandleType>(receiver.getType());
              Type referenceType = sim::ManagedRefType::get(
                  context, *type, receiverType.getClassName());
              auto reference = sim::SimClassFieldRefOp::create(
                  initializerBuilder, getSemanticLocation(property),
                  referenceType, receiver, field);
              auto store = sim::SimManagedStoreOp::create(
                  initializerBuilder, getSemanticLocation(property), value,
                  reference);
              UnitAttr marker = builder.getUnitAttr();
              sim::set<sim::metadata::PreparedInitializer>(
                  value.getDefiningOp(), marker);
              sim::set<sim::metadata::PreparedInitializer>(reference, marker);
              sim::set<sim::metadata::PreparedInitializer>(store, marker);
            }
            continue;
          }
          Operation *cloned = initializerBuilder.clone(*initializer.front());
          if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property))
            sim::set<sim::metadata::InitializeField>(cloned, field);
        }
      };
      bool constructor =
          subroutine && subroutine.getIsConstructor().value_or(false);
      bool initialized = false;
      if (constructor && owner && !owner.getBaseClass()) {
        clonePropertyInitializers(bodyBuilder);
        initialized = true;
      }
      if (constructor && owner && owner.getBaseClass()) {
        bool hasExplicitSuperCall = false;
        for (Operation *child : getChildren(unit.source))
          child->walk([&](semantic::SVNewClassExpressionOp construct) {
            hasExplicitSuperCall |= construct.getIsSuperClass();
          });
        auto baseHandle =
            dyn_cast<semantic::ClassHandleType>(*owner.getBaseClass());
        auto base = baseHandle
                        ? semanticClasses.find(
                              baseHandle.getClassName().getLeafReference())
                        : semanticClasses.end();
        if (base == semanticClasses.end()) {
          emitError(getSemanticLocation(owner))
              << "constructor cannot resolve its base class";
          invalid = true;
        } else if (!hasExplicitSuperCall) {
          semantic::SVCallExpressionOp extendsCall;
          for (Operation *member : getChildren(owner)) {
            auto call = dyn_cast<semantic::SVCallExpressionOp>(member);
            auto target =
                call ? dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
                           resolveDirectCallee(call))
                     : semantic::SVSubroutineSymbolOp{};
            if (!target || !target.getIsConstructor().value_or(false) ||
                getOwningClass(target) != base->second)
              continue;
            extendsCall = call;
            break;
          }
          if (extendsCall) {
            auto cloned = cast<semantic::SVCallExpressionOp>(
                bodyBuilder.clone(*extendsCall));
            // Slang represents a constructor call in an extends clause as a
            // direct child of the class rather than of the explicit
            // constructor. Execute it with the current object as the base
            // receiver before initializing the derived fields.
            sim::mark<sim::metadata::ClassSuper>(cloned);
          } else if (semantic::SVSubroutineSymbolOp baseConstructor =
                         constructorSourceFor(base->second)) {
            SmallVector<Operation *> defaults;
            bool defaultsValid = true;
            for (Operation *member : getChildren(baseConstructor)) {
              auto formal =
                  dyn_cast<semantic::SVFormalArgumentSymbolOp>(member);
              if (!formal)
                continue;
              SmallVector<Operation *> initializer = getChildren(formal);
              if (initializer.size() != 1) {
                emitError(getSemanticLocation(subroutine))
                    << "implicit base constructor call requires a default "
                       "for every formal";
                invalid = true;
                defaultsValid = false;
                break;
              }
              defaults.push_back(initializer.front());
            }
            if (defaultsValid) {
              OperationState callState(
                  getSemanticLocation(subroutine),
                  semantic::SVCallExpressionOp::getOperationName());
              callState.addAttribute(
                  "node_id", builder.getI64IntegerAttr(subroutine.getNodeId()));
              callState.addAttribute(
                  "semantic_type",
                  TypeAttr::get(semantic::VoidType::get(context)));
              callState.addAttribute("callee_name",
                                     builder.getStringAttr("new"));
              callState.addAttribute("is_system_call",
                                     builder.getBoolAttr(false));
              callState.addAttribute(
                  "subroutine_kind",
                  semantic::SVSubroutineKindAttr::get(
                      context, baseConstructor.getSubroutineKind()));
              callState.addAttribute(
                  "argument_count", builder.getI64IntegerAttr(defaults.size()));
              callState.addAttribute("has_this_class",
                                     builder.getBoolAttr(false));
              callState.addAttribute("is_super_class",
                                     builder.getBoolAttr(true));
              callState.addAttribute("has_output_arguments",
                                     builder.getBoolAttr(false));
              callState.addAttribute(
                  "referenced_path",
                  builder.getStringAttr(getHierarchyName(baseConstructor)));
              callState.addAttribute("has_iterator_expression",
                                     builder.getBoolAttr(false));
              callState.addAttribute("has_inline_constraints",
                                     builder.getBoolAttr(false));
              callState.addAttribute("constraint_restrictions",
                                     builder.getArrayAttr({}));
              SmallVector<int64_t> defaulted(defaults.size(), 1);
              callState.addAttribute("defaulted_arguments",
                                     builder.getDenseI64ArrayAttr(defaulted));
              callState.addRegion();
              auto call = cast<semantic::SVCallExpressionOp>(
                  bodyBuilder.create(callState));
              call.getBody().emplaceBlock();
              OpBuilder argumentBuilder =
                  OpBuilder::atBlockEnd(&call.getBody().front());
              for (Operation *argument : defaults)
                argumentBuilder.clone(*argument);
            }
          } else if (FlatSymbolRefAttr baseConstructor =
                         constructorSymbolFor(base->second)) {
            Type baseReceiverType = sim::ClassHandleType::get(
                context,
                FlatSymbolRefAttr::get(
                    context, classSymbols.lookup(base->second).getValue()));
            Value receiver = unit.function.getBody().front().getArgument(1);
            Value baseReceiver = sim::SimClassCastOp::create(
                bodyBuilder, getSemanticLocation(subroutine), baseReceiverType,
                receiver);
            SmallVector<Value> baseCaptures;
            Operation *baseCaptureSource =
                constructorCaptureSourceFor(base->second);
            for (const auto &capture : unitCaptures[baseCaptureSource]) {
              if (usesContextStorage(baseCaptureSource, capture))
                continue;
              Value value = lookupCaptureArgument(capture.first);
              if (!value) {
                emitError(getSemanticLocation(subroutine))
                    << "constructor has no binding for base capture: "
                    << capture.first;
                invalid = true;
                break;
              }
              baseCaptures.push_back(value);
            }
            sim::SimClassDirectCallOp::create(
                bodyBuilder, getSemanticLocation(subroutine), TypeRange{},
                baseConstructor, baseReceiver, baseCaptures);
          } else {
            emitError(getSemanticLocation(subroutine))
                << "constructor cannot resolve its base constructor";
            invalid = true;
          }
          clonePropertyInitializers(bodyBuilder);
          initialized = true;
        }
      }
      bool moveBody = subroutine && !constructor &&
                      sourceUseCounts.lookup(unit.source) == 1 &&
                      !sourcesWithNestedUnits.contains(unit.source);
      for (Operation *child : getChildren(unit.source)) {
        // Declarative children remain in the frozen semantic symbol table.
        // Cloning any Symbol into the isolated simulation function would put
        // it below an operation without the SymbolTable trait.
        if (isa<SymbolOpInterface>(child))
          continue;
        if (sim::has<sim::metadata::PropagationDelays>(unit.function) &&
            isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(child))
          continue;
        Operation *clonedChild = child;
        if (moveBody)
          child->moveBefore(bodyBuilder.getInsertionBlock(),
                            bodyBuilder.getInsertionBlock()->end());
        else
          clonedChild = bodyBuilder.clone(*child);
        if (constructor && owner && owner.getBaseClass() && !initialized) {
          Operation *superStatement = nullptr;
          clonedChild->walk([&](semantic::SVNewClassExpressionOp construct) {
            if (!construct.getIsSuperClass() || superStatement)
              return;
            Operation *anchor = construct;
            while (anchor != clonedChild &&
                   !isa<semantic::SVStatementListOp>(anchor->getParentOp()))
              anchor = anchor->getParentOp();
            superStatement =
                isa<semantic::SVStatementListOp>(anchor->getParentOp())
                    ? anchor
                    : clonedChild;
          });
          if (superStatement) {
            OpBuilder initializerBuilder(superStatement);
            initializerBuilder.setInsertionPointAfter(superStatement);
            clonePropertyInitializers(initializerBuilder);
            initialized = true;
          }
        }
      }
      if (constructor && !initialized)
        clonePropertyInitializers(bodyBuilder);
    }
    // Materialize declaration initializers before annotating calls. A walk is
    // not required to revisit operations inserted beneath the current node,
    // so doing both in one walk could leave calls in local initializers
    // without their frozen callee contract.
    unit.function.walk([&](semantic::SVVariableDeclStatementOp declaration) {
      auto symbol = semanticSymbols.find(
          declaration.getReferencedSymbol().getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      SmallVector<Operation *> initializer = getChildren(symbol->second);
      if (initializer.empty())
        return;
      // A static variable owns a separate zero-time initializer code unit,
      // invoked by the root before any process is spawned.  Re-cloning that
      // initializer into its procedural declaration would evaluate it a
      // second time on first execution (and would require a second, different
      // capture ABI).  The declaration is only a lexical occurrence of the
      // already initialized descriptor-backed object.
      if (auto variable =
              dyn_cast<semantic::SVVariableSymbolOp>(symbol->second);
          variable &&
          variable.getLifetime() == semantic::SVVariableLifetime::Static)
        return;
      OpBuilder declarationBuilder =
          OpBuilder::atBlockEnd(&declaration->getRegion(0).front());
      auto memberOrdinals = symbol->second->getAttrOfType<DenseI64ArrayAttr>(
          "talos.aggregate_member_initializer_ordinals");
      if (!memberOrdinals) {
        declarationBuilder.clone(*initializer.front());
        return;
      }
      if (initializer.size() != static_cast<size_t>(memberOrdinals.size())) {
        emitError(getSemanticLocation(symbol->second))
            << "aggregate member initializer metadata has "
            << memberOrdinals.size() << " ordinals but " << initializer.size()
            << " expressions";
        invalid = true;
        return;
      }
      sim::mark<sim::metadata::AggregateMemberInitializers>(declaration);
      for (auto [expression, ordinal] :
           llvm::zip_equal(initializer, memberOrdinals.asArrayRef())) {
        Operation *cloned = declarationBuilder.clone(*expression);
        sim::set<sim::metadata::InitializeSubelement>(
            cloned, builder.getI64IntegerAttr(ordinal));
      }
    });
    auto propertyInitializer =
        dyn_cast<semantic::SVClassPropertySymbolOp>(unit.source);
    bool staticInitializer =
        isa<semantic::SVVariableSymbolOp>(unit.source) ||
        (propertyInitializer && propertyInitializer.getLifetime() ==
                                    semantic::SVVariableLifetime::Static);
    unit.function.walk([&](Operation *nested) {
      if (sim::has<sim::metadata::InitializeStatic>(nested))
        if (auto snapshot = sampleDefaultSnapshots.find(unit.source);
            snapshot != sampleDefaultSnapshots.end())
          sim::set<sim::metadata::InitializeSampleDefault>(
              nested, builder.getI64IntegerAttr(snapshot->second));
      if (auto call = dyn_cast<semantic::SVCallExpressionOp>(nested)) {
        freezeCallContract(call);
        return;
      }
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested)) {
        auto symbol = semanticSymbols.find(
            named.getReferencedSymbol().getLeafReference());
        if (symbol == semanticSymbols.end())
          return;
        // Freeze the declaration default before semantic symbols are erased.
        // History underflow must not use the variable's later current value.
        if (auto snapshot = sampleDefaultSnapshots.find(symbol->second);
            snapshot != sampleDefaultSnapshots.end())
          sim::set<sim::metadata::SampleDefaultSnapshot>(
              named, builder.getI64IntegerAttr(snapshot->second));
        auto sampledVariable =
            dyn_cast<semantic::SVVariableSymbolOp>(symbol->second);
        auto sampledProperty =
            dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
        if (sampledVariable ||
            (sampledProperty && sampledProperty.getLifetime() ==
                                    semantic::SVVariableLifetime::Static)) {
          if (sampledVariable && sampledVariable.getLifetime() ==
                                     semantic::SVVariableLifetime::Automatic) {
            sim::mark<sim::metadata::SampleDefaultCurrent>(named);
          } else {
            auto initializer = getChildren(symbol->second);
            if (initializer.size() == 1 &&
                !sim::has<sim::metadata::SampleDefaultSnapshot>(named)) {
              if (auto spelling = getConstantSpelling(initializer.front()))
                sim::set<sim::metadata::SampleDefaultConstant>(
                    named, builder.getStringAttr(*spelling));
              else
                sim::mark<sim::metadata::SampleDefaultDynamic>(named);
            }
          }
        }
        if (staticInitializer)
          if (auto constant = staticLiteralNets.find(symbol->second);
              constant != staticLiteralNets.end())
            sim::set<sim::metadata::StaticNetConstant>(named, constant->second);
        if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
                semantic::SVSpecparamSymbolOp>(symbol->second))
          copyConstantSymbolValue(named, symbol->second);
        auto field = classFieldSymbols.find(symbol->second);
        auto property =
            dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
        if (field != classFieldSymbols.end() &&
            (!property ||
             property.getLifetime() != semantic::SVVariableLifetime::Static)) {
          sim::set<sim::metadata::ClassField>(named, field->second);
          if (Type storageType =
                  classes.covergroupFieldStorageTypes.lookup(symbol->second))
            cov::set<cov::FieldStorageType>(named, TypeAttr::get(storageType));
        }
        return;
      }
      if (auto hierarchical =
              dyn_cast<semantic::SVHierarchicalValueExpressionOp>(nested)) {
        auto symbol = semanticSymbols.find(
            hierarchical.getReferencedSymbol().getLeafReference());
        if (symbol != semanticSymbols.end()) {
          if (staticInitializer)
            if (auto constant = staticLiteralNets.find(symbol->second);
                constant != staticLiteralNets.end())
              sim::set<sim::metadata::StaticNetConstant>(hierarchical,
                                                         constant->second);
          if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
                  semantic::SVSpecparamSymbolOp>(symbol->second))
            copyConstantSymbolValue(hierarchical, symbol->second);
        }
        return;
      }
      if (auto member =
              dyn_cast<semantic::SVMemberAccessExpressionOp>(nested)) {
        auto symbol = semanticSymbols.find(
            member.getReferencedSymbol().getLeafReference());
        if (symbol == semanticSymbols.end())
          return;
        if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
                semantic::SVSpecparamSymbolOp>(symbol->second)) {
          copyConstantSymbolValue(member, symbol->second);
          return;
        }
        auto field = classFieldSymbols.find(symbol->second);
        auto property =
            dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
        if (field != classFieldSymbols.end() &&
            (!property ||
             property.getLifetime() != semantic::SVVariableLifetime::Static)) {
          sim::set<sim::metadata::ClassField>(member, field->second);
          if (Type storageType =
                  classes.covergroupFieldStorageTypes.lookup(symbol->second))
            cov::set<cov::FieldStorageType>(member, TypeAttr::get(storageType));
        }
        return;
      }
    });
    if (unit.entryKind != sim::EntryKind::Function &&
        unit.entryKind != sim::EntryKind::Observer) {
      sim::SimReturnOp::create(bodyBuilder, getSemanticLocation(unit.source),
                               ValueRange{});
    } else if (type.getNumResults() != 0) {
      auto placeholder = UnrealizedConversionCastOp::create(
          bodyBuilder, getSemanticLocation(unit.source), type.getResults(),
          ValueRange{});
      sim::mark<sim::metadata::Placeholder>(placeholder);
      sim::SimReturnOp::create(bodyBuilder, getSemanticLocation(unit.source),
                               placeholder.getResults());
    } else {
      sim::SimReturnOp::create(bodyBuilder, getSemanticLocation(unit.source),
                               ValueRange{});
    }
  }

  // IEEE 1800-2017 25.7.4 defines an extern fork/join interface task as one
  // concurrent call to every elaborated provider. Materialize that contract
  // only for designs that contain such a task: the ordinary direct-call and
  // virtual-interface machinery continues to call the interface stub, while
  // its prepared body becomes a static spawn/join aggregate with no runtime
  // dispatch inventory.
  if (!preparedUnits.externForkJoinTargets.empty()) {
    [&]() LLVM_ATTRIBUTE_NOINLINE {
      llvm::DenseMap<Operation *, PreparedUnit *> unitsBySource;
      unitsBySource.reserve(units.size());
      for (PreparedUnit &unit : units)
        unitsBySource.try_emplace(unit.source, &unit);

      llvm::DenseSet<uint64_t> codeUnitIDs;
      codeUnitIDs.insert(rootCodeUnitID);
      for (const PreparedUnit &unit : units)
        codeUnitIDs.insert(unit.id);

      SmallVector<Operation *> orderedStubs;
      orderedStubs.reserve(preparedUnits.externForkJoinTargets.size());
      for (const auto &aggregation : preparedUnits.externForkJoinTargets)
        orderedStubs.push_back(aggregation.first);
      llvm::sort(orderedStubs, [](Operation *lhs, Operation *rhs) {
        return getHierarchyName(lhs) < getHierarchyName(rhs);
      });

      OpBuilder aggregateBuilder =
          OpBuilder::atBlockEnd(&design.getBody().front());
      for (Operation *stubSource : orderedStubs) {
        PreparedUnit *stubUnit = unitsBySource.lookup(stubSource);
        auto stub =
            dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(stubSource);
        if (!stubUnit || !stubUnit->function ||
            stubUnit->entryKind != sim::EntryKind::Task || !stub) {
          emitError(getSemanticLocation(stubSource))
              << "interface extern fork/join task has no prepared task unit";
          invalid = true;
          continue;
        }
        sim::SimFuncOp aggregate = stubUnit->function;
        Location location = getSemanticLocation(stubSource);

        // Context and formal arguments form the shared public prefix. Direct
        // task output/inout formals additionally carry one copy-out reference.
        unsigned publicArguments = 1;
        for (Operation *child : getChildren(stubSource)) {
          auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
          if (!formal)
            continue;
          ++publicArguments;
          if (formal.getDirection() == semantic::SVArgumentDirection::Out ||
              formal.getDirection() == semantic::SVArgumentDirection::InOut)
            ++publicArguments;
        }
        if (aggregate.getNumArguments() < publicArguments) {
          emitError(location)
              << "interface extern fork/join task has an incomplete formal ABI";
          invalid = true;
          continue;
        }

        llvm::StringMap<unsigned> aggregateCaptures;
        if (ArrayAttr bindings = sim::get<sim::metadata::Bindings>(aggregate)) {
          for (Attribute attribute : bindings) {
            auto binding = dyn_cast<sim::ArgumentBindingAttr>(attribute);
            if (!binding || binding.getArgument() < publicArguments)
              continue;
            auto inserted = aggregateCaptures.try_emplace(
                binding.getPath().getValue(), binding.getArgument());
            if (!inserted.second &&
                inserted.first->second != binding.getArgument()) {
              emitError(location)
                  << "interface extern fork/join task has an ambiguous capture "
                     "binding for '"
                  << binding.getPath().getValue() << "'";
              invalid = true;
            }
          }
        }
        if (invalid)
          continue;

        SmallVector<sim::SimFuncOp> branches;
        SmallVector<SmallVector<unsigned>> branchArguments;
        auto aggregation = preparedUnits.externForkJoinTargets.find(stubSource);
        assert(aggregation != preparedUnits.externForkJoinTargets.end());
        ArrayRef<Operation *> providers = aggregation->second;
        branches.reserve(providers.size());
        for (auto [providerIndex, providerSource] :
             llvm::enumerate(providers)) {
          PreparedUnit *providerUnit = unitsBySource.lookup(providerSource);
          if (!providerUnit || !providerUnit->function ||
              providerUnit->entryKind != sim::EntryKind::Task) {
            emitError(getSemanticLocation(providerSource))
                << "interface extern fork/join provider has no prepared task "
                   "unit";
            invalid = true;
            break;
          }
          sim::SimFuncOp provider = providerUnit->function;
          if (provider.getNumArguments() < publicArguments) {
            emitError(getSemanticLocation(providerSource))
                << "interface extern fork/join provider has an incomplete "
                   "formal ABI";
            invalid = true;
            break;
          }
          bool incompatible = false;
          for (unsigned argument = 0; argument != publicArguments; ++argument)
            incompatible |= aggregate.getArgumentTypes()[argument] !=
                            provider.getArgumentTypes()[argument];
          if (incompatible) {
            emitError(getSemanticLocation(providerSource))
                << "interface extern fork/join provider prepared formal ABI "
                   "does not match its interface task";
            invalid = true;
            break;
          }

          llvm::DenseMap<unsigned, StringRef> providerCapturePaths;
          if (ArrayAttr bindings = sim::get<sim::metadata::Bindings>(provider))
            for (Attribute attribute : bindings)
              if (auto binding = dyn_cast<sim::ArgumentBindingAttr>(attribute);
                  binding && binding.getArgument() >= publicArguments)
                providerCapturePaths.try_emplace(binding.getArgument(),
                                                 binding.getPath().getValue());

          SmallVector<unsigned> providerOperandArguments;
          providerOperandArguments.reserve(provider.getNumArguments());
          for (unsigned argument = 0; argument != publicArguments; ++argument)
            providerOperandArguments.push_back(argument);
          for (unsigned argument = publicArguments;
               argument != provider.getNumArguments(); ++argument) {
            auto path = providerCapturePaths.find(argument);
            auto aggregateArgument = path == providerCapturePaths.end()
                                         ? aggregateCaptures.end()
                                         : aggregateCaptures.find(path->second);
            if (aggregateArgument == aggregateCaptures.end() ||
                aggregate.getArgumentTypes()[aggregateArgument->second] !=
                    provider.getArgumentTypes()[argument]) {
              emitError(getSemanticLocation(providerSource))
                  << "interface extern fork/join provider capture has no "
                     "matching aggregate argument";
              invalid = true;
              break;
            }
            providerOperandArguments.push_back(aggregateArgument->second);
          }
          if (invalid)
            break;

          std::string hierarchy = (Twine(getHierarchyName(stubSource)) +
                                   ".$extern_forkjoin." + Twine(providerIndex))
                                      .str();
          uint64_t codeUnitID = stableCodeUnitID(hierarchy);
          if (!codeUnitIDs.insert(codeUnitID).second) {
            emitError(location)
                << "stable code-unit ID collision for '" << hierarchy << "'";
            invalid = true;
            break;
          }
          std::string symbol = (Twine(aggregate.getSymName()) +
                                ".extern_forkjoin." + Twine(providerIndex))
                                   .str();
          uint64_t scopeID =
              codeUnitDeclarations.lookup(stubSource).getScopeId();
          sim::SimCodeUnitDeclOp::create(
              aggregateBuilder, location, codeUnitID, scopeID,
              sim::EntryKind::Fork, aggregateBuilder.getStringAttr(hierarchy),
              aggregateBuilder.getStringAttr(
                  "interface extern fork/join branch"),
              aggregateBuilder.getUnitAttr());

          SmallVector<Type> branchInputs;
          SmallVector<DictionaryAttr> argumentAttrs;
          branchInputs.reserve(providerOperandArguments.size());
          argumentAttrs.reserve(providerOperandArguments.size());
          for (unsigned argument : providerOperandArguments) {
            branchInputs.push_back(aggregate.getArgumentTypes()[argument]);
            argumentAttrs.push_back(aggregate.getArgAttrDict(argument));
          }
          SmallVector<NamedAttribute> attributes{
              aggregateBuilder.getNamedAttr(
                  "code_unit_id",
                  aggregateBuilder.getI64IntegerAttr(codeUnitID)),
              aggregateBuilder.getNamedAttr("internal",
                                            aggregateBuilder.getUnitAttr()),
              sim::named<sim::metadata::HierarchicalName>(
                  aggregateBuilder.getStringAttr(hierarchy))};
          const StringRef inheritedAttributes[] = {
              sim::metadata::DelayScale::getNameStr(),
              sim::metadata::DelayQuantum::getNameStr(), "home_region",
              "domain"};
          for (StringRef name : inheritedAttributes)
            if (Attribute attribute = aggregate->getAttr(name))
              attributes.push_back(
                  aggregateBuilder.getNamedAttr(name, attribute));
          sim::SimFuncOp branch = sim::SimFuncOp::create(
              aggregateBuilder, location, symbol,
              FunctionType::get(context, branchInputs, {}),
              sim::EntryKind::Fork, attributes, argumentAttrs);
          SymbolTable::setSymbolVisibility(branch,
                                           SymbolTable::Visibility::Private);
          Block &entry = branch.getBody().front();
          auto aggregateControlID =
              sim::get<sim::metadata::ControlTargetId>(aggregate);
          Block *controlExit = nullptr;
          Block *callBlock = &entry;
          Value controlActivation;
          if (aggregateControlID) {
            controlExit = new Block();
            branch.getBody().push_back(controlExit);
            callBlock = new Block();
            branch.getBody().push_back(callBlock);
            OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
            controlActivation = sim::SimControlEnterOp::create(
                entryBuilder, location, aggregateControlID);
            sim::SimControlBoundaryOp::create(
                entryBuilder, location, controlActivation, ValueRange{},
                schedule::ContinuationSiteAttr{}, controlExit, callBlock);
            OpBuilder exitBuilder = OpBuilder::atBlockEnd(controlExit);
            sim::SimReturnOp::create(exitBuilder, location, ValueRange{});
          }
          Block *continuation = new Block();
          branch.getBody().push_back(continuation);
          SmallVector<Value> providerOperands;
          providerOperands.append(entry.getArguments().begin(),
                                  entry.getArguments().end());
          OpBuilder branchBuilder = OpBuilder::atBlockEnd(callBlock);
          sim::SimTaskCallOp::create(
              branchBuilder, location,
              FlatSymbolRefAttr::get(context, provider.getSymName()),
              providerOperands,
              branchBuilder.getI64IntegerAttr(providerOperands.size()),
              schedule::ContinuationSiteAttr{}, continuation);
          OpBuilder continuationBuilder = OpBuilder::atBlockEnd(continuation);
          if (controlActivation) {
            sim::SimControlLeaveOp::create(continuationBuilder, location,
                                           controlActivation);
            cf::BranchOp::create(continuationBuilder, location, controlExit);
          } else {
            sim::SimReturnOp::create(continuationBuilder, location,
                                     ValueRange{});
          }
          sim::mark<sim::metadata::Lowered>(branch);
          branches.push_back(branch);
          branchArguments.push_back(std::move(providerOperandArguments));
        }
        if (invalid)
          continue;

        Region &body = aggregate.getBody();
        body.getBlocks().clear();
        Block *entry = new Block();
        body.push_back(entry);
        for (Type input : aggregate.getArgumentTypes())
          entry->addArgument(input, location);
        OpBuilder bodyBuilder = OpBuilder::atBlockEnd(entry);
        if (branches.empty()) {
          Value contextValue = entry->getArgument(0);
          Value descriptor = arith::ConstantOp::create(
              bodyBuilder, location, bodyBuilder.getI32Type(),
              bodyBuilder.getI32IntegerAttr(static_cast<int32_t>(0x80000002u)));
          Value message = sim::SimBytesConstantOp::create(
                              bodyBuilder, location,
                              "ERROR: interface extern fork/join task has no "
                              "implementation")
                              .getResult();
          sim::SimDisplayOp::create(
              bodyBuilder, location, contextValue, descriptor,
              ValueRange{message}, true, sim::Radix::Decimal,
              bodyBuilder.getDenseI32ArrayAttr({0}),
              sim::get<sim::metadata::HierarchicalName>(aggregate),
              StringAttr{}, sim::get<sim::metadata::DelayScale>(aggregate),
              IntegerAttr{});
          sim::SimErrorOp::create(bodyBuilder, location, contextValue);
          sim::SimReturnOp::create(bodyBuilder, location, ValueRange{});
        } else {
          SmallVector<Value> processes;
          for (auto [branch, arguments] :
               llvm::zip_equal(branches, branchArguments)) {
            SmallVector<Value> operands;
            operands.reserve(arguments.size());
            for (unsigned argument : arguments)
              operands.push_back(entry->getArgument(argument));
            processes.push_back(sim::SimSpawnOp::create(bodyBuilder, location,
                                                        branch.getSymNameAttr(),
                                                        operands, ArrayAttr{},
                                                        ArrayAttr{})
                                    .getProcess());
          }
          Block *continuation = new Block();
          body.push_back(continuation);
          sim::SimSuspendJoinOp::create(
              bodyBuilder, location, sim::JoinKind::All, processes,
              processes.size(), schedule::ContinuationSiteAttr{},
              sim::EventRegionAttr{}, continuation);
          OpBuilder continuationBuilder = OpBuilder::atBlockEnd(continuation);
          sim::SimReturnOp::create(continuationBuilder, location, ValueRange{});
        }
        sim::mark<sim::metadata::Lowered>(aggregate);
      }
    }();
  }
  if (invalid)
    return abort();

  // Plain object.randomize() has one immutable plan per target class. Generic
  // UVM code can invoke the same set of plans from many class specializations;
  // expanding every plan into every caller creates hundreds of thousands of
  // duplicate SSA operations. Materialize each plain plan once as a private
  // class helper and leave only the dynamic type tests and helper calls in the
  // original units. Calls with inline constraints, explicit property lists,
  // checker mode, or constraint restrictions remain local to their caller.
  struct SharedRandomizeAlternative {
    semantic::SVCallExpressionOp call;
    sim::SimFuncOp parent;
    unsigned depth;
  };
  llvm::StringMap<SmallVector<SharedRandomizeAlternative>> sharedPlans;
  for (PreparedUnit &unit : units) {
    if (!unit.function)
      continue;
    unit.function.walk([&](semantic::SVCallExpressionOp call) {
      bool classDispatch = sim::has<sim::metadata::RandomizeDispatch>(call);
      bool nestedDispatch =
          sim::has<sim::metadata::RandomizeNestedDispatch>(call);
      if ((!classDispatch && !nestedDispatch) ||
          call.getHasInlineConstraints() || call.getArgumentCount() != 1 ||
          sim::has<sim::metadata::RandomizeCheckerOnly>(call) ||
          sim::has<sim::metadata::RandomizeExplicitProperties>(call))
        return;
      auto restrictions = call.getConstraintRestrictions();
      if (restrictions && !restrictions.empty())
        return;
      unsigned depth = 0;
      for (Operation *ancestor = call->getParentOp();
           ancestor && ancestor != unit.function;
           ancestor = ancestor->getParentOp())
        depth += isa<semantic::SVCallExpressionOp>(ancestor);
      for (Operation *child : getChildren(call)) {
        auto alternative = dyn_cast<semantic::SVCallExpressionOp>(child);
        auto planClass =
            alternative
                ? sim::get<sim::metadata::RandomizePlanClass>(alternative)
                : FlatSymbolRefAttr{};
        if (!planClass ||
            (!sim::has<sim::metadata::Randomize>(alternative) &&
             !sim::has<sim::metadata::RandomizeNestedDispatch>(alternative)))
          continue;
        std::string key =
            (Twine(classDispatch ? "class|" : "nested|") + planClass.getValue())
                .str();
        if (nestedDispatch) {
          llvm::raw_string_ostream stream(key);
          stream << '|';
          if (Attribute field =
                  sim::get<sim::metadata::RandomizeNestedDispatchField>(call))
            field.print(stream);
          if (Attribute path = call->getAttr(
                  sim::metadata::RandomizeNestedDispatchSelectionPath::
                      getNameStr()))
            path.print(stream);
          stream << '|';
          if (Attribute selections =
                  sim::get<sim::metadata::RandomizeNestedPlans>(alternative))
            selections.print(stream);
        }
        sharedPlans[key].push_back({alternative, unit.function, depth});
      }
    });
  }

  auto bindingPath = [](Attribute binding) -> StringRef {
    return TypeSwitch<Attribute, StringRef>(binding)
        .Case<sim::ArgumentBindingAttr, sim::DescriptorBindingAttr,
              sim::LocalBindingAttr, sim::ConstantBindingAttr>(
            [](auto value) { return value.getPath().getValue(); })
        .Default([](Attribute) { return StringRef{}; });
  };
  auto bindingMap = [&](sim::SimFuncOp function) {
    llvm::StringMap<Attribute> result;
    if (auto bindings = sim::get<sim::metadata::Bindings>(function))
      for (Attribute binding : bindings)
        if (StringRef path = bindingPath(binding); !path.empty())
          result[path] = binding;
    return result;
  };
  std::function<void(Attribute, bool, llvm::StringSet<> &, llvm::StringSet<> &,
                     const llvm::StringMap<Attribute> &)>
      collectPlanStrings;
  collectPlanStrings = [&](Attribute attribute, bool readContext,
                           llvm::StringSet<> &required,
                           llvm::StringSet<> &reads,
                           const llvm::StringMap<Attribute> &bindings) {
    if (auto string = dyn_cast<StringAttr>(attribute)) {
      StringRef value = string.getValue();
      if (bindings.contains(value))
        required.insert(value);
      if (readContext)
        reads.insert(value);
      return;
    }
    if (auto hook = dyn_cast<sim::RandomizeHookAttr>(attribute)) {
      if (ArrayAttr captures = hook.getCaptures())
        collectPlanStrings(captures, readContext, required, reads, bindings);
      if (ArrayAttr hookReads = hook.getReads())
        collectPlanStrings(hookReads, /*readContext=*/true, required, reads,
                           bindings);
      return;
    }
    if (auto callee = dyn_cast<sim::VirtualInterfaceCalleeAttr>(attribute)) {
      collectPlanStrings(callee.getCaptures(), readContext, required, reads,
                         bindings);
      collectPlanStrings(callee.getWrites(), readContext, required, reads,
                         bindings);
      collectPlanStrings(callee.getReads(), /*readContext=*/true, required,
                         reads, bindings);
      return;
    }
    if (auto dictionary = dyn_cast<DictionaryAttr>(attribute)) {
      for (NamedAttribute named : dictionary) {
        StringRef name = named.getName().strref();
        collectPlanStrings(named.getValue(),
                           readContext || name.contains("read"), required,
                           reads, bindings);
      }
      return;
    }
    attribute.walkImmediateSubElements(
        [&](Attribute element) {
          collectPlanStrings(element, readContext, required, reads, bindings);
        },
        [](Type) {});
  };

  OpBuilder helperBuilder = OpBuilder::atBlockEnd(&design.getBody().front());
  SmallVector<StringRef> planOrder;
  for (auto &entry : sharedPlans)
    planOrder.push_back(entry.getKey());
  llvm::sort(planOrder, [&](StringRef lhs, StringRef rhs) {
    auto maxDepth = [&](StringRef key) {
      return llvm::max_element(sharedPlans.find(key)->second,
                               [](const SharedRandomizeAlternative &lhs,
                                  const SharedRandomizeAlternative &rhs) {
                                 return lhs.depth < rhs.depth;
                               })
          ->depth;
    };
    unsigned lhsDepth = maxDepth(lhs);
    unsigned rhsDepth = maxDepth(rhs);
    return lhsDepth != rhsDepth ? lhsDepth > rhsDepth : lhs < rhs;
  });
  for (StringRef key : planOrder) {
    auto &entry = *sharedPlans.find(key);
    if (entry.second.size() < 2)
      continue;
    SharedRandomizeAlternative representative = entry.second.front();
    auto parentBindings = bindingMap(representative.parent);
    llvm::StringSet<> requiredPaths;
    llvm::StringSet<> readPaths;
    SmallVector<Operation *> children = getChildren(representative.call);
    auto receiverIndex =
        sim::get<sim::metadata::RandomReceiverIndex>(representative.call);
    if (!receiverIndex || receiverIndex.getValue().isNegative() ||
        receiverIndex.getValue().getActiveBits() > 64 ||
        receiverIndex.getValue().getZExtValue() >= children.size())
      continue;
    Operation *receiver = children[receiverIndex.getValue().getZExtValue()];
    representative.call->walk([&](Operation *nested) {
      if (nested == receiver)
        return WalkResult::skip();
      for (NamedAttribute named : nested->getAttrs()) {
        StringRef name = named.getName().strref();
        collectPlanStrings(named.getValue(), name.contains("read"),
                           requiredPaths, readPaths, parentBindings);
      }
      return WalkResult::advance();
    });
    // Frozen dispatch metadata may repeat the receiver's lexical path on the
    // plan operation itself. The helper's explicit class argument replaces
    // every such occurrence, so it is not a caller-local capture.
    receiver->walk([&](Operation *nested) {
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
        requiredPaths.erase(named.getReferencedPath());
      else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(nested))
        requiredPaths.erase(hierarchical.getReferencedPath());
    });

    SmallVector<StringRef> orderedPaths;
    for (const auto &path : requiredPaths)
      orderedPaths.push_back(path.getKey());
    llvm::sort(orderedPaths);
    bool supported = true;
    for (StringRef path : orderedPaths) {
      Attribute binding = parentBindings.lookup(path);
      auto argument = dyn_cast_or_null<sim::ArgumentBindingAttr>(binding);
      if (isa_and_nonnull<sim::LocalBindingAttr>(binding) ||
          (argument && (argument.getKind() != sim::UnitArgumentKind::Direct ||
                        argument.getCopyOut()))) {
        supported = false;
        break;
      }
    }
    if (!supported)
      continue;

    // Every caller must expose the same capture ABI. Context descriptors and
    // constants need no explicit operand; direct captures must agree in type.
    for (SharedRandomizeAlternative &candidate : entry.second) {
      auto candidateBindings = bindingMap(candidate.parent);
      for (StringRef path : orderedPaths) {
        Attribute expected = parentBindings.lookup(path);
        Attribute actual = candidateBindings.lookup(path);
        if (!actual || actual.getTypeID() != expected.getTypeID()) {
          supported = false;
          break;
        }
        auto expectedArgument = dyn_cast<sim::ArgumentBindingAttr>(expected);
        auto actualArgument = dyn_cast<sim::ArgumentBindingAttr>(actual);
        if (!expectedArgument && actual != expected) {
          supported = false;
          break;
        }
        if (expectedArgument &&
            (candidate.parent.getFunctionType().getInput(
                 actualArgument.getArgument()) !=
                 representative.parent.getFunctionType().getInput(
                     expectedArgument.getArgument()) ||
             actualArgument.getKind() != expectedArgument.getKind() ||
             actualArgument.getCopyOut() != expectedArgument.getCopyOut() ||
             actualArgument.getLvalueNode() !=
                 expectedArgument.getLvalueNode() ||
             candidate.parent.getArgAttrDict(actualArgument.getArgument()) !=
                 representative.parent.getArgAttrDict(
                     expectedArgument.getArgument()))) {
          supported = false;
          break;
        }
      }
      if (!supported)
        break;
    }
    if (!supported)
      continue;

    auto planClass =
        sim::get<sim::metadata::RandomizePlanClass>(representative.call);
    FailureOr<Type> resultType = getNormalizedSemanticType(representative.call);
    if (!planClass || failed(resultType)) {
      invalid = true;
      break;
    }
    Type receiverType = sim::ClassHandleType::get(context, planClass);
    SmallVector<Type> inputs{sim::ContextType::get(context), receiverType};
    SmallVector<DictionaryAttr> argumentAttrs{
        captureMetadata(builder, sim::CaptureKind::Context),
        captureMetadata(builder, sim::CaptureKind::Formal)};
    SmallVector<Attribute> helperBindings;
    SmallVector<Attribute> capturePaths;
    for (StringRef path : orderedPaths) {
      Attribute binding = parentBindings.lookup(path);
      if (isa<sim::DescriptorBindingAttr, sim::ConstantBindingAttr>(binding)) {
        helperBindings.push_back(binding);
        continue;
      }
      auto argument = cast<sim::ArgumentBindingAttr>(binding);
      unsigned oldIndex = argument.getArgument();
      unsigned newIndex = inputs.size();
      inputs.push_back(
          representative.parent.getFunctionType().getInput(oldIndex));
      argumentAttrs.push_back(representative.parent.getArgAttrDict(oldIndex));
      helperBindings.push_back(sim::ArgumentBindingAttr::get(
          context, argument.getPath(), newIndex, argument.getKind(),
          /*copyOut=*/false, argument.getLvalueNode(), argument.getCopyIn()));
      capturePaths.push_back(builder.getStringAttr(path));
    }

    SmallVector<StringRef> orderedReads;
    for (const auto &path : readPaths)
      orderedReads.push_back(path.getKey());
    llvm::sort(orderedReads);
    SmallVector<Attribute> readCapturePaths;
    for (StringRef path : orderedReads)
      readCapturePaths.push_back(builder.getStringAttr(path));

    uint64_t keyID = stableCodeUnitID(key);
    std::string symbol = (Twine("__talos_randomize_plan_") +
                          planClass.getValue() + "_" + Twine(keyID))
                             .str();
    std::string hierarchy =
        (Twine("$randomize::") + planClass.getValue() + "::" + Twine(keyID))
            .str();
    uint64_t codeUnitID = stableCodeUnitID(hierarchy);
    sim::SimCodeUnitDeclOp::create(
        helperBuilder, getSemanticLocation(representative.call), codeUnitID,
        uint64_t{0}, sim::EntryKind::Function,
        helperBuilder.getStringAttr(hierarchy),
        helperBuilder.getStringAttr("shared object randomization plan"),
        UnitAttr{});
    SmallVector<NamedAttribute> attrs{
        sim::named<sim::metadata::Bindings>(
            helperBuilder.getArrayAttr(helperBindings)),
        helperBuilder.getNamedAttr("code_unit_id",
                                   helperBuilder.getI64IntegerAttr(codeUnitID)),
        sim::named<sim::metadata::ThisArgument>(
            helperBuilder.getI32IntegerAttr(1)),
        helperBuilder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
        helperBuilder.getNamedAttr("domain",
                                   sim::ExecutionDomainAttr::get(
                                       context, sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            helperBuilder.getStringAttr(hierarchy))};
    auto helper = sim::SimFuncOp::create(
        helperBuilder, getSemanticLocation(representative.call), symbol,
        FunctionType::get(context, inputs, {*resultType}),
        sim::EntryKind::Function, attrs, argumentAttrs);
    SymbolTable::setSymbolVisibility(helper, SymbolTable::Visibility::Private);
    OpBuilder bodyBuilder = OpBuilder::atBlockEnd(&helper.getBody().front());
    OperationState returnState(
        getSemanticLocation(representative.call),
        semantic::SVReturnStatementOp::getOperationName());
    returnState.addAttribute("node_id", helperBuilder.getI64IntegerAttr(
                                            representative.call.getNodeId()));
    returnState.addRegion();
    Operation *returnOp = bodyBuilder.create(returnState);
    returnOp->getRegion(0).emplaceBlock();
    OpBuilder returnBuilder =
        OpBuilder::atBlockEnd(&returnOp->getRegion(0).front());
    auto cloned = cast<semantic::SVCallExpressionOp>(
        returnBuilder.clone(*representative.call));
    sim::mark<sim::metadata::RandomizeHelperReceiver>(cloned);
    auto placeholder = UnrealizedConversionCastOp::create(
        bodyBuilder, getSemanticLocation(representative.call),
        TypeRange{*resultType}, ValueRange{});
    sim::mark<sim::metadata::Placeholder>(placeholder);
    sim::SimReturnOp::create(bodyBuilder,
                             getSemanticLocation(representative.call),
                             placeholder.getResults());

    FlatSymbolRefAttr helperRef =
        FlatSymbolRefAttr::get(context, helper.getSymName());
    ArrayAttr captures = helperBuilder.getArrayAttr(capturePaths);
    ArrayAttr reads = helperBuilder.getArrayAttr(readCapturePaths);
    for (SharedRandomizeAlternative &candidate : entry.second) {
      sim::set<sim::metadata::RandomizeHelper>(candidate.call, helperRef);
      sim::set<sim::metadata::RandomizeHelperCaptures>(candidate.call,
                                                       captures);
      sim::set<sim::metadata::RandomizeHelperReadCaptures>(candidate.call,
                                                           reads);
    }
  }
  if (invalid)
    return abort();

  llvm::DenseMap<Operation *, sim::SimFuncOp> unitFunctions;
  for (PreparedUnit &unit : units)
    if (unit.function)
      unitFunctions[unit.source] = unit.function;

  // Slang omits an executable subroutine node for an implicit constructor.
  // Materialize that lifecycle edge explicitly so `new` without a declared
  // constructor still performs base construction and declaration-order
  // property initialization.
  for (semantic::SVClassTypeOp classType : classSources) {
    FlatSymbolRefAttr constructor =
        implicitConstructorSymbols.lookup(classType);
    if (!constructor)
      continue;
    Type receiverType = sim::ClassHandleType::get(
        context, FlatSymbolRefAttr::get(
                     context, classSymbols.lookup(classType).getValue()));
    SmallVector<Type> inputs{sim::ContextType::get(context), receiverType};
    SmallVector<DictionaryAttr> argAttrs{
        captureMetadata(builder, sim::CaptureKind::Context),
        captureMetadata(builder, sim::CaptureKind::Formal)};
    SmallVector<Attribute> bindings;
    for (const auto &capture : unitCaptures[classType]) {
      if (usesContextStorage(classType, capture)) {
        bindings.push_back(sim::DescriptorBindingAttr::get(
            context, builder.getStringAttr(capture.first), capture.second.id,
            sim::RefType::get(context, capture.second.type)));
        continue;
      }
      sim::CaptureKind captureKind = sim::CaptureKind::Storage;
      Type handleType;
      switch (capture.second.kind) {
      case DescriptorInfo::Kind::Storage:
        captureKind = sim::CaptureKind::Storage;
        handleType = sim::RefType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Net:
        captureKind = sim::CaptureKind::Net;
        handleType = sim::NetType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Driver:
        captureKind = sim::CaptureKind::Driver;
        handleType = sim::DriverType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Event:
        captureKind = sim::CaptureKind::Event;
        handleType = sim::EventType::get(context);
        break;
      }
      unsigned argument = inputs.size();
      inputs.push_back(handleType);
      DictionaryAttr metadata =
          captureMetadata(builder, captureKind, capture.second.id);
      SmallVector<NamedAttribute> metadataAttrs(metadata.begin(),
                                                metadata.end());
      if (capture.second.kind == DescriptorInfo::Kind::Driver &&
          capture.second.delayedNet)
        metadataAttrs.push_back(
            sim::named<sim::metadata::DelayedNet>(builder.getUnitAttr()));
      if (capture.second.rootType &&
          (capture.second.viewOffset != 0 ||
           capture.second.rootType != capture.second.type)) {
        metadataAttrs.push_back(sim::named<sim::metadata::DescriptorRootType>(
            TypeAttr::get(capture.second.rootType)));
        metadataAttrs.push_back(sim::named<sim::metadata::DescriptorLow>(
            builder.getI64IntegerAttr(capture.second.viewOffset)));
        if (!capture.second.viewIndices.empty())
          metadataAttrs.push_back(sim::named<sim::metadata::DescriptorIndices>(
              builder.getDenseI64ArrayAttr(capture.second.viewIndices)));
        if (capture.second.aggregateViewType)
          metadataAttrs.push_back(
              sim::named<sim::metadata::DescriptorAggregateType>(
                  TypeAttr::get(capture.second.aggregateViewType)));
        if (capture.second.packedViewOffset != 0 ||
            capture.second.aggregateViewType != capture.second.type)
          metadataAttrs.push_back(
              sim::named<sim::metadata::DescriptorPackedLow>(
                  builder.getI64IntegerAttr(capture.second.packedViewOffset)));
      }
      argAttrs.push_back(builder.getDictionaryAttr(metadataAttrs));
      bindings.push_back(sim::ArgumentBindingAttr::get(
          context, builder.getStringAttr(capture.first), argument,
          sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
          /*copyIn=*/true));
    }
    for (const PreparedConstant &constant : unitConstants[classType])
      bindings.push_back(sim::ConstantBindingAttr::get(
          context, builder.getStringAttr(constant.path), constant.value));
    FunctionType type = FunctionType::get(context, inputs, {});
    std::string hierarchy =
        (getHierarchyName(classType) + Twine("::new")).str();
    uint64_t codeUnitID = stableCodeUnitID(hierarchy);
    sim::SimCodeUnitDeclOp::create(
        builder, getSemanticLocation(classType), codeUnitID, uint64_t{0},
        sim::EntryKind::Function, builder.getStringAttr(hierarchy),
        builder.getStringAttr("implicit constructor"), builder.getUnitAttr());
    SmallVector<NamedAttribute> attrs{
        builder.getNamedAttr("code_unit_id",
                             builder.getI64IntegerAttr(codeUnitID)),
        sim::named<sim::metadata::ThisArgument>(builder.getI32IntegerAttr(1)),
        sim::named<sim::metadata::Constructor>(builder.getUnitAttr()),
        sim::named<sim::metadata::Bindings>(builder.getArrayAttr(bindings)),
        builder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
        builder.getNamedAttr("domain",
                             sim::ExecutionDomainAttr::get(
                                 context, sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            builder.getStringAttr(hierarchy))};
    sim::SimFuncOp function = sim::SimFuncOp::create(
        builder, getSemanticLocation(classType), constructor.getValue(), type,
        sim::EntryKind::Function, attrs, argAttrs);
    SymbolTable::setSymbolVisibility(function,
                                     SymbolTable::Visibility::Private);
    OpBuilder bodyBuilder = OpBuilder::atBlockEnd(&function.getBody().front());
    Value receiver = function.getBody().front().getArgument(1);
    llvm::StringMap<Value> captureValues;
    unsigned captureArgument = 2;
    for (const auto &capture : unitCaptures[classType]) {
      if (usesContextStorage(classType, capture))
        continue;
      captureValues[capture.first] =
          function.getBody().front().getArgument(captureArgument++);
    }

    if (std::optional<Type> baseType = classType.getBaseClass()) {
      auto baseHandle = dyn_cast<semantic::ClassHandleType>(*baseType);
      auto base = baseHandle ? semanticClasses.find(
                                   baseHandle.getClassName().getLeafReference())
                             : semanticClasses.end();
      FlatSymbolRefAttr baseConstructor =
          base == semanticClasses.end() ? FlatSymbolRefAttr{}
                                        : constructorSymbolFor(base->second);
      if (!baseConstructor) {
        emitError(getSemanticLocation(classType))
            << "implicit constructor cannot resolve its base constructor";
        invalid = true;
      } else {
        Type baseReceiverType = sim::ClassHandleType::get(
            context,
            FlatSymbolRefAttr::get(
                context, classSymbols.lookup(base->second).getValue()));
        semantic::SVCallExpressionOp baseCall;
        for (Operation *child : getChildren(classType)) {
          auto candidate = dyn_cast<semantic::SVCallExpressionOp>(child);
          Operation *target =
              candidate ? resolveDirectCallee(candidate) : nullptr;
          if (target &&
              directCalleeNames.lookup(target) == baseConstructor.getValue()) {
            baseCall = candidate;
            break;
          }
        }
        if (baseCall) {
          auto cloned =
              cast<semantic::SVCallExpressionOp>(bodyBuilder.clone(*baseCall));
          freezeCallContract(cloned);
          // An extends-clause constructor call is represented as an ordinary
          // semantic call. It still uses the current object as the base-class
          // receiver, just like an explicit super.new call.
          sim::mark<sim::metadata::ClassSuper>(cloned);
        } else if (semantic::SVSubroutineSymbolOp baseConstructorSource =
                       constructorSourceFor(base->second)) {
          SmallVector<Operation *> defaults;
          bool defaultsValid = true;
          for (Operation *member : getChildren(baseConstructorSource)) {
            auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(member);
            if (!formal)
              continue;
            SmallVector<Operation *> initializer = getChildren(formal);
            if (initializer.size() != 1) {
              emitError(getSemanticLocation(classType))
                  << "implicit constructor requires a default for every "
                     "base-constructor formal";
              invalid = true;
              defaultsValid = false;
              break;
            }
            defaults.push_back(initializer.front());
          }
          if (defaultsValid) {
            OperationState callState(
                getSemanticLocation(classType),
                semantic::SVCallExpressionOp::getOperationName());
            callState.addAttribute(
                "node_id", builder.getI64IntegerAttr(classType.getNodeId()));
            callState.addAttribute(
                "semantic_type",
                TypeAttr::get(semantic::VoidType::get(context)));
            callState.addAttribute("callee_name", builder.getStringAttr("new"));
            callState.addAttribute("is_system_call",
                                   builder.getBoolAttr(false));
            callState.addAttribute(
                "subroutine_kind",
                semantic::SVSubroutineKindAttr::get(
                    context, baseConstructorSource.getSubroutineKind()));
            callState.addAttribute("argument_count",
                                   builder.getI64IntegerAttr(defaults.size()));
            callState.addAttribute("has_this_class",
                                   builder.getBoolAttr(false));
            callState.addAttribute("is_super_class", builder.getBoolAttr(true));
            callState.addAttribute("has_output_arguments",
                                   builder.getBoolAttr(false));
            callState.addAttribute(
                "referenced_path",
                builder.getStringAttr(getHierarchyName(baseConstructorSource)));
            callState.addAttribute("has_iterator_expression",
                                   builder.getBoolAttr(false));
            callState.addAttribute("has_inline_constraints",
                                   builder.getBoolAttr(false));
            callState.addAttribute("constraint_restrictions",
                                   builder.getArrayAttr({}));
            SmallVector<int64_t> defaulted(defaults.size(), 1);
            callState.addAttribute("defaulted_arguments",
                                   builder.getDenseI64ArrayAttr(defaulted));
            callState.addRegion();
            auto call = cast<semantic::SVCallExpressionOp>(
                bodyBuilder.create(callState));
            call.getBody().emplaceBlock();
            OpBuilder argumentBuilder =
                OpBuilder::atBlockEnd(&call.getBody().front());
            for (Operation *argument : defaults)
              argumentBuilder.clone(*argument);
            freezeCallContract(call);
            sim::mark<sim::metadata::ClassSuper>(call);
          }
        } else {
          Value baseReceiver = sim::SimClassCastOp::create(
              bodyBuilder, getSemanticLocation(classType), baseReceiverType,
              receiver);
          SmallVector<Value> baseCaptures;
          Operation *baseCaptureSource =
              constructorCaptureSourceFor(base->second);
          for (const auto &capture : unitCaptures[baseCaptureSource]) {
            if (usesContextStorage(baseCaptureSource, capture))
              continue;
            Value value = captureValues.lookup(capture.first);
            if (!value) {
              emitError(getSemanticLocation(classType))
                  << "implicit constructor has no binding for base capture: "
                  << capture.first;
              invalid = true;
              break;
            }
            baseCaptures.push_back(value);
          }
          sim::SimClassDirectCallOp::create(
              bodyBuilder, getSemanticLocation(classType), TypeRange{},
              baseConstructor, baseReceiver, baseCaptures);
        }
      }
    }

    for (Operation *member : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static ||
          classes.covergroupFieldStorageTypes.count(property))
        continue;
      SmallVector<Operation *> initializer = getChildren(property);
      if (initializer.empty()) {
        FailureOr<Type> type = getNormalizedSemanticType(property);
        FlatSymbolRefAttr field = classFieldSymbols.lookup(property);
        if (succeeded(type) && field) {
          Value value = createDefaultValue(
              bodyBuilder, getSemanticLocation(property), *type);
          if (!value) {
            emitError(getSemanticLocation(property))
                << "class property has no default initialization value";
            invalid = true;
            continue;
          }
          auto receiverType = cast<sim::ClassHandleType>(receiver.getType());
          Type referenceType = sim::ManagedRefType::get(
              context, *type, receiverType.getClassName());
          Value reference = sim::SimClassFieldRefOp::create(
              bodyBuilder, getSemanticLocation(property), referenceType,
              receiver, field);
          auto store = sim::SimManagedStoreOp::create(
              bodyBuilder, getSemanticLocation(property), value, reference);
          UnitAttr marker = builder.getUnitAttr();
          sim::set<sim::metadata::PreparedInitializer>(
              value.getDefiningOp(), marker);
          sim::set<sim::metadata::PreparedInitializer>(
              reference.getDefiningOp(), marker);
          sim::set<sim::metadata::PreparedInitializer>(store, marker);
        }
        continue;
      }
      Operation *cloned = bodyBuilder.clone(*initializer.front());
      if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property))
        sim::set<sim::metadata::InitializeField>(cloned, field);
    }
    function.walk([&](Operation *expression) {
      if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression))
        freezeCallContract(call);
      // Implicit constructor initializers are cloned after the ordinary unit
      // walk. Freeze their field and constant references as for method bodies.
      if (!isa<semantic::SVNamedValueExpressionOp,
               semantic::SVMemberAccessExpressionOp>(expression))
        return;
      auto reference = expression->getAttrOfType<SymbolRefAttr>(
          "referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (symbol == semanticSymbols.end())
        return;
      if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
              semantic::SVSpecparamSymbolOp>(symbol->second))
        copyConstantSymbolValue(expression, symbol->second);
      auto property =
          dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static)
        return;
      if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property)) {
        sim::set<sim::metadata::ClassField>(expression, field);
        if (Type storageType =
                classes.covergroupFieldStorageTypes.lookup(property))
          cov::set<cov::FieldStorageType>(expression, TypeAttr::get(storageType));
      }
    });
    sim::SimReturnOp::create(bodyBuilder, getSemanticLocation(classType),
                             ValueRange{});
  }
  if (invalid)
    return abort();

  for (semantic::SVClassTypeOp classType : classSources) {
    for (Operation *child : getChildren(classType)) {
      auto method = getClassMethod(child);
      if (!method || method.getIsBuiltin().value_or(false))
        continue;
      bool isPure = method.getIsPure().value_or(false);
      sim::SimFuncOp typedImplementation = unitFunctions.lookup(method);
      if (!typedImplementation && !isPure) {
        method.emitError("concrete class method has no executable code unit");
        invalid = true;
        continue;
      }
      FlatSymbolRefAttr methodSymbol = classMethodSymbols.lookup(method);
      if (!methodSymbol) {
        method.emitError("class method has no frozen descriptor symbol");
        invalid = true;
        continue;
      }
      bool isVirtual = method.getIsVirtual().value_or(false);
      IntegerAttr slot =
          isVirtual
              ? builder.getI64IntegerAttr(virtualMethodSlots.lookup(method))
              : IntegerAttr{};
      IntegerAttr signatureID =
          isVirtual ? builder.getI64IntegerAttr(
                          virtualMethodSignatures.lookup(method))
                    : IntegerAttr{};
      IntegerAttr interfaceOrdinal =
          classType.getIsInterface() && isVirtual
              ? builder.getI64IntegerAttr(
                    classes.interfaceMethodOrdinals.lookup(method))
              : IntegerAttr{};
      sim::SimFuncOp implementation =
          isPure ? sim::SimFuncOp{} : typedImplementation;
      FlatSymbolRefAttr implementationRef =
          implementation
              ? FlatSymbolRefAttr::get(context, implementation.getSymName())
              : FlatSymbolRefAttr{};
      Type functionType = typedImplementation
                              ? Type(typedImplementation.getFunctionType())
                              : Type(FunctionType::get(context, {}, {}));
      sim::SimClassMethodDeclOp declaration = sim::SimClassMethodDeclOp::create(
          builder, getSemanticLocation(method),
          builder.getStringAttr(methodSymbol.getValue()),
          FlatSymbolRefAttr::get(context,
                                 classSymbols.lookup(classType).getValue()),
          TypeAttr::get(functionType), slot, signatureID, interfaceOrdinal,
          implementationRef, builder.getBoolAttr(isVirtual),
          builder.getBoolAttr(isPure),
          builder.getBoolAttr(method.getIsStatic().value_or(false)),
          builder.getBoolAttr(method.getSubroutineKind() ==
                              semantic::SVSubroutineKind::Task),
          builder.getBoolAttr(method.getIsFinal().value_or(false)),
          builder.getStringAttr(getDebugName(method)));
      // Class methods are internal to the closed elaborated design. Direct
      // calls name their descriptor explicitly; virtual calls receive the
      // complete compatible target set below. This lets ordinary symbol DCE
      // discard unused method families before per-function lowering.
      SymbolTable::setSymbolVisibility(declaration,
                                       SymbolTable::Visibility::Private);
      // IEEE 1800-2023 8.6/8.20: direct calls keep the selected declaration
      // even after normalization to simulation.call. This private symbol
      // cycle does not keep an unreachable method alive, but lets bytecode
      // later request its exact native entry without retaining every method.
      if (implementation)
        sim::set<sim::metadata::ClassMethod>(
            implementation,
            FlatSymbolRefAttr::get(context, declaration.getSymName()));
    }
  }
  if (invalid)
    return abort();

  // IEEE 1800-2017 6.6.7: a user-defined net is atomic, and a change to any
  // raw driver schedules evaluation of its optional resolution function in
  // Active (or Reactive for program-originated updates). Materialize one
  // compact continuous process per net. Ordinary packed nets never enter this
  // path, preserving their vectorized and bitwise resolver fast paths.
  {
    DenseMap<uint64_t, sim::SimNetDeclOp> netDeclarations;
    DenseMap<uint64_t, SmallVector<sim::SimDriverDeclOp>> netDrivers;
    for (sim::SimNetDeclOp net :
         design.getBody().front().getOps<sim::SimNetDeclOp>())
      netDeclarations[net.getId()] = net;
    for (sim::SimDriverDeclOp driver :
         design.getBody().front().getOps<sim::SimDriverDeclOp>())
      netDrivers[driver.getNetId()].push_back(driver);
    for (auto &[id, drivers] : netDrivers)
      llvm::sort(drivers,
                 [](sim::SimDriverDeclOp lhs, sim::SimDriverDeclOp rhs) {
                   return lhs.getId() < rhs.getId();
                 });

    // Port elaboration represents one physical net as several declarations
    // joined by bitwise connectivity runs. Resolution, however, belongs to
    // the complete user-net component. Collapse declarations here only for
    // generated user resolution; the ordinary packed-net topology remains
    // unchanged and keeps its optimized bitwise representation.
    DenseMap<uint64_t, uint64_t> componentParent;
    for (auto [id, declaration] : netDeclarations)
      componentParent[id] = id;
    std::function<uint64_t(uint64_t)> findComponent =
        [&](uint64_t id) -> uint64_t {
      uint64_t parent = componentParent.lookup(id);
      if (parent == id)
        return id;
      return componentParent[id] = findComponent(parent);
    };
    auto joinComponent = [&](uint64_t lhs, uint64_t rhs) {
      if (!netDeclarations.contains(lhs) || !netDeclarations.contains(rhs))
        return;
      uint64_t lhsRoot = findComponent(lhs);
      uint64_t rhsRoot = findComponent(rhs);
      if (lhsRoot != rhsRoot)
        componentParent[std::max(lhsRoot, rhsRoot)] =
            std::min(lhsRoot, rhsRoot);
    };
    for (sim::SimNetConnectDeclOp connection :
         design.getBody().front().getOps<sim::SimNetConnectDeclOp>())
      joinComponent(connection.getLhsNetId(), connection.getRhsNetId());
    DenseMap<uint64_t, SmallVector<uint64_t>> componentMembers;
    for (auto [id, declaration] : netDeclarations)
      componentMembers[findComponent(id)].push_back(id);
    for (auto &[root, members] : componentMembers)
      llvm::sort(members);

    llvm::DenseSet<uint64_t> reactiveDriverIDs;
    for (PreparedUnit &unit : units) {
      if (!unit.function ||
          unit.function.getHomeRegion() != sim::EventRegion::Reactive)
        continue;
      for (unsigned index = 1; index < unit.function.getNumArguments();
           ++index) {
        if (!isa<sim::DriverType>(unit.function.getArgumentTypes()[index]))
          continue;
        auto descriptor = unit.function.getArgAttrOfType<IntegerAttr>(
            index, sim::metadata::DescriptorId::getNameStr());
        if (descriptor)
          reactiveDriverIDs.insert(descriptor.getValue().getZExtValue());
      }
    }

    uint64_t generatedOrdinal = 0;
    SmallVector<PreparedUnit> generatedUnits;
    for (auto &[componentRoot, members] : componentMembers) {
      sim::SimNetDeclOp net;
      for (uint64_t member : members) {
        sim::SimNetDeclOp candidate = netDeclarations.lookup(member);
        if (sim::has<sim::metadata::UserDefinedNet>(candidate)) {
          net = candidate;
          break;
        }
      }
      if (!net)
        continue;
      SmallVector<sim::SimDriverDeclOp> componentDrivers;
      for (uint64_t member : members)
        llvm::append_range(componentDrivers, netDrivers[member]);
      llvm::sort(componentDrivers,
                 [](sim::SimDriverDeclOp lhs, sim::SimDriverDeclOp rhs) {
                   return lhs.getId() < rhs.getId();
                 });
      ArrayRef<sim::SimDriverDeclOp> drivers = componentDrivers;
      bool hasReactiveDriver = llvm::any_of(drivers, [&](auto driver) {
        return reactiveDriverIDs.contains(driver.getId());
      });
      bool hasActiveDriver = llvm::any_of(drivers, [&](auto driver) {
        return !reactiveDriverIDs.contains(driver.getId());
      });
      bool mixedDriverRegions = hasActiveDriver && hasReactiveDriver;
      sim::EventRegion primaryRegion = hasActiveDriver
                                           ? sim::EventRegion::Active
                                           : sim::EventRegion::Reactive;
      auto resolutionPath =
          sim::get<sim::metadata::ResolutionFunctionPath>(net);
      auto resolutionSymbol =
          sim::get<sim::metadata::ResolutionFunctionSymbol>(net);
      sim::SimFuncOp resolutionFunction;
      Operation *resolutionSource = nullptr;
      if (resolutionPath) {
        auto semantic =
            resolutionSymbol
                ? semanticSymbols.find(resolutionSymbol.getLeafReference())
                : semanticSymbols.end();
        resolutionSource =
            semantic == semanticSymbols.end() ? nullptr : semantic->second;
        auto resolutionSubroutine =
            dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(resolutionSource);
        if (resolutionSubroutine &&
            resolutionSubroutine.getDefaultLifetime() !=
                semantic::SVVariableLifetime::Automatic) {
          emitError(getSemanticLocation(resolutionSource))
              << "user-defined net resolution function '"
              << resolutionPath.getValue() << "' must be automatic";
          invalid = true;
          continue;
        }
        resolutionFunction = resolutionSource
                                 ? unitFunctions.lookup(resolutionSource)
                                 : sim::SimFuncOp{};
        if (!resolutionFunction) {
          net.emitError() << "user-defined net resolution function '"
                          << resolutionPath.getValue()
                          << "' has no executable code unit";
          invalid = true;
          continue;
        }
        semantic::SVFormalArgumentSymbolOp driverArgument;
        for (Operation *child : getChildren(resolutionSource))
          if (auto formal =
                  dyn_cast<semantic::SVFormalArgumentSymbolOp>(child)) {
            driverArgument = formal;
            break;
          }
        bool mutatesDriverArray = false;
        if (driverArgument) {
          StringAttr argumentSymbol = driverArgument.getSymNameAttr();
          resolutionFunction.walk([&](Operation *nested) {
            SymbolRefAttr reference;
            if (auto named =
                    dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
              reference = named.getReferencedSymbol();
            else if (auto hierarchical =
                         dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                             nested))
              reference = hierarchical.getReferencedSymbol();
            if (!reference ||
                reference.getLeafReference() != argumentSymbol.getValue())
              return;
            if (isWrittenResolutionReference(nested)) {
              mutatesDriverArray = true;
              return;
            }
            auto call = nested->getParentOfType<semantic::SVCallExpressionOp>();
            if (call && call.getIsSystemCall() &&
                call.getCalleeName() == "delete")
              mutatesDriverArray = true;
          });
        }
        if (mutatesDriverArray) {
          emitError(getSemanticLocation(resolutionSource))
              << "user-defined net resolution function '"
              << resolutionPath.getValue()
              << "' writes or resizes its driver-value input array";
          invalid = true;
          continue;
        }
        auto written = unitWrittenCaptures.find(resolutionSource);
        if (written != unitWrittenCaptures.end() && !written->second.empty()) {
          emitError(getSemanticLocation(resolutionSource))
              << "user-defined net resolution function '"
              << resolutionPath.getValue()
              << "' preserves state or has side effects through design "
                 "storage";
          invalid = true;
          continue;
        }
        llvm::DenseSet<Operation *> visitedFunctions;
        std::function<bool(Operation *)> hasSemanticSideEffect =
            [&](Operation *source) {
              if (!source || !visitedFunctions.insert(source).second)
                return false;
              Operation *body = source;
              if (sim::SimFuncOp lowered = unitFunctions.lookup(source))
                body = lowered;
              bool sideEffect = false;
              body->walk([&](semantic::SVCallExpressionOp call) {
                if (sideEffect)
                  return;
                if (call.getIsSystemCall()) {
                  sideEffect =
                      isStatefulResolutionSystemCall(call.getCalleeName());
                  return;
                }
                Operation *target = resolveDirectCallee(call);
                auto subroutine =
                    dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(target);
                if (!subroutine) {
                  // An unresolved user call cannot be proven side-effect-free.
                  sideEffect = true;
                  return;
                }
                if (subroutine.getIsDpiImport().value_or(false)) {
                  sideEffect = !subroutine.getIsPure().value_or(false);
                  return;
                }
                if (subroutine.getSubroutineKind() ==
                    semantic::SVSubroutineKind::Task) {
                  sideEffect = true;
                  return;
                }
                sideEffect = hasSemanticSideEffect(target);
              });
              return sideEffect;
            };
        if (hasSemanticSideEffect(resolutionSource)) {
          emitError(getSemanticLocation(resolutionSource))
              << "user-defined net resolution function '"
              << resolutionPath.getValue()
              << "' has a stateful or externally visible side effect";
          invalid = true;
          continue;
        }
      } else if (drivers.size() > 1) {
        net.emitError() << "unresolved user-defined net has multiple drivers";
        invalid = true;
        continue;
      }
      if (!resolutionFunction && drivers.empty())
        continue;
      for (uint64_t member : members)
        sim::remove<sim::metadata::ResolutionFunctionSymbol>(
            netDeclarations.lookup(member));

      llvm::DenseSet<uint64_t> rawDriverIDs;
      for (sim::SimDriverDeclOp driver : drivers)
        rawDriverIDs.insert(driver.getId());
      for (PreparedUnit &unit : units)
        for (unsigned index = 1; index < unit.function.getNumArguments();
             ++index) {
          auto descriptor = unit.function.getArgAttrOfType<IntegerAttr>(
              index, sim::metadata::DescriptorId::getNameStr());
          if (isa<sim::DriverType>(unit.function.getArgumentTypes()[index]) &&
              descriptor &&
              rawDriverIDs.contains(descriptor.getValue().getZExtValue()))
            unit.function.setArgAttr(index,
                                     sim::metadata::UserNetDriver::getNameStr(),
                                     builder.getUnitAttr());
        }

      std::string hierarchy =
          (net.getHierarchicalName().value_or(StringRef{"$user_net"}) +
           (mixedDriverRegions ? ".$resolution.active" : ".$resolution"))
              .str();
      uint64_t codeUnitID = stableCodeUnitID(hierarchy);
      if (llvm::any_of(units,
                       [&](const PreparedUnit &unit) {
                         return unit.id == codeUnitID;
                       }) ||
          codeUnitID == rootCodeUnitID) {
        net.emitError() << "stable code-unit ID collision for '" << hierarchy
                        << "'";
        invalid = true;
        continue;
      }
      std::string symbol =
          (Twine("__talos_user_net_resolver_") + Twine(generatedOrdinal++))
              .str();
      sim::SimCodeUnitDeclOp::create(
          builder, net.getLoc(), codeUnitID, net.getScopeId(),
          sim::EntryKind::Continuous, builder.getStringAttr(hierarchy),
          builder.getStringAttr("user-defined net resolution"), UnitAttr{});

      SmallVector<Type> inputTypes{sim::ContextType::get(context)};
      SmallVector<DictionaryAttr> argumentAttrs{
          captureMetadata(builder, sim::CaptureKind::Context)};
      for (uint64_t member : members) {
        sim::SimNetDeclOp memberNet = netDeclarations.lookup(member);
        if (memberNet.getType() != net.getType()) {
          memberNet.emitError()
              << "connected user-defined net component has incompatible "
                 "member type "
              << memberNet.getType() << "; expected " << net.getType();
          invalid = true;
          break;
        }
        inputTypes.push_back(sim::NetType::get(context, net.getType()));
        argumentAttrs.push_back(
            captureMetadata(builder, sim::CaptureKind::Net, member));
      }
      if (invalid)
        continue;
      for (sim::SimDriverDeclOp driver : drivers) {
        inputTypes.push_back(sim::DriverType::get(context, net.getType()));
        NamedAttrList attrs(
            captureMetadata(builder, sim::CaptureKind::Driver, driver.getId()));
        attrs.set(sim::metadata::UserNetDriver::getNameStr(),
                  builder.getUnitAttr());
        argumentAttrs.push_back(attrs.getDictionary(context));
      }
      SmallVector<NamedAttribute> functionAttrs{
          builder.getNamedAttr("code_unit_id",
                               builder.getI64IntegerAttr(codeUnitID)),
          builder.getNamedAttr(
              "home_region", sim::EventRegionAttr::get(context, primaryRegion)),
          builder.getNamedAttr("domain",
                               sim::ExecutionDomainAttr::get(
                                   context, sim::ExecutionDomain::Design)),
          sim::named<sim::metadata::HierarchicalName>(
              builder.getStringAttr(hierarchy)),
          sim::named<sim::metadata::Lowered>(builder.getUnitAttr())};
      auto resolver = sim::SimFuncOp::create(
          builder, net.getLoc(), symbol,
          FunctionType::get(context, inputTypes, TypeRange{}),
          sim::EntryKind::Continuous, functionAttrs, argumentAttrs);
      Block *entry = &resolver.getBody().front();
      Block *loop = new Block;
      resolver.getBody().push_back(loop);
      OpBuilder entryBuilder = OpBuilder::atBlockEnd(entry);
      Value contributionArray;
      if (resolutionFunction) {
        Type arrayType = sim::DynamicArrayType::get(context, net.getType());
        FailureOr<ContainerElementDescriptor> descriptor =
            describeContainerElement(net.getType(), net.getLoc());
        if (failed(descriptor)) {
          invalid = true;
          resolver.erase();
          continue;
        }
        Value size = arith::ConstantOp::create(
            entryBuilder, net.getLoc(), entryBuilder.getI64Type(),
            entryBuilder.getI64IntegerAttr(drivers.size()));
        contributionArray = sim::SimContainerCreateOp::create(
            entryBuilder, net.getLoc(), arrayType, size, descriptor->typeID,
            static_cast<sim::ElementKind>(descriptor->kind),
            static_cast<sim::ElementFlags>(descriptor->flags),
            descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
            entryBuilder.getDenseI64ArrayAttr(descriptor->traceOffsets),
            entryBuilder.getDenseI32ArrayAttr(descriptor->traceKinds),
            static_cast<sim::ContainerKind>(TALOS_RT_CONTAINER_DYNAMIC_ARRAY),
            uint64_t{0});
      }
      cf::BranchOp::create(entryBuilder, net.getLoc(), loop);
      OpBuilder resolverBuilder = OpBuilder::atBlockBegin(loop);
      Value runtimeContext = entry->getArgument(0);
      SmallVector<Value> netHandles;
      for (unsigned index = 0; index != members.size(); ++index)
        netHandles.push_back(entry->getArgument(index + 1));
      SmallVector<Value> driverHandles;
      SmallVector<Value> contributions;
      for (unsigned index = 0; index != drivers.size(); ++index) {
        Value handle = entry->getArgument(index + 1 + members.size());
        bool reactive =
            reactiveDriverIDs.contains(componentDrivers[index].getId());
        if ((primaryRegion == sim::EventRegion::Reactive) == reactive)
          driverHandles.push_back(handle);
        contributions.push_back(sim::SimDriverReadOp::create(
            resolverBuilder, net.getLoc(), net.getType(), handle));
      }

      Value resolved;
      if (!resolutionFunction) {
        resolved = contributions.front();
      } else {
        for (auto [index, contribution] : llvm::enumerate(contributions)) {
          Value ordinal = arith::ConstantOp::create(
              resolverBuilder, net.getLoc(), resolverBuilder.getI64Type(),
              resolverBuilder.getI64IntegerAttr(index));
          sim::SimContainerWriteOp::create(resolverBuilder, net.getLoc(),
                                           contributionArray, ordinal,
                                           contribution);
        }
        SmallVector<Value> operands{runtimeContext, contributionArray};
        // Resolution functions are required to be automatic and side-effect
        // free. Constant-free functions therefore need no additional state;
        // accept direct descriptor captures as well so legal package reads do
        // not force a runtime callback ABI.
        for (unsigned index = 2; index < resolutionFunction.getNumArguments();
             ++index) {
          DictionaryAttr attrs = resolutionFunction.getArgAttrDict(index);
          auto kind = dyn_cast_or_null<sim::CaptureKindAttr>(
              attrs ? attrs.get(sim::metadata::CaptureKind::getNameStr())
                    : Attribute{});
          auto descriptorID =
              attrs ? attrs.getAs<IntegerAttr>(
                          sim::metadata::DescriptorId::getNameStr())
                    : IntegerAttr{};
          if (!kind || !descriptorID) {
            resolutionFunction.emitError()
                << "resolution-function capture #" << index
                << " is not a materializable descriptor";
            invalid = true;
            break;
          }
          uint64_t capturedID = descriptorID.getValue().getZExtValue();
          Type capturedType = resolutionFunction.getArgumentTypes()[index];
          Value capture;
          switch (kind.getValue()) {
          case sim::CaptureKind::Storage:
            capture = sim::SimContextStorageOp::create(
                resolverBuilder, net.getLoc(), capturedType, runtimeContext,
                resolverBuilder.getI64IntegerAttr(capturedID));
            break;
          case sim::CaptureKind::Net:
            capture = sim::SimContextNetOp::create(
                resolverBuilder, net.getLoc(), capturedType, runtimeContext,
                resolverBuilder.getI64IntegerAttr(capturedID));
            break;
          case sim::CaptureKind::Driver:
            capture = sim::SimContextDriverOp::create(
                resolverBuilder, net.getLoc(), capturedType, runtimeContext,
                resolverBuilder.getI64IntegerAttr(capturedID));
            break;
          case sim::CaptureKind::Event:
            capture = sim::SimContextEventOp::create(
                resolverBuilder, net.getLoc(), capturedType, runtimeContext,
                resolverBuilder.getI64IntegerAttr(capturedID));
            break;
          case sim::CaptureKind::Context:
          case sim::CaptureKind::Formal:
          case sim::CaptureKind::Value:
            resolutionFunction.emitError()
                << "resolution-function capture #" << index
                << " has an unsupported binding kind";
            invalid = true;
            break;
          }
          if (capture)
            operands.push_back(capture);
        }
        if (invalid) {
          resolver.erase();
          continue;
        }
        auto call = sim::SimCallOp::create(
            resolverBuilder, net.getLoc(), TypeRange{net.getType()},
            FlatSymbolRefAttr::get(context, resolutionFunction.getSymName()),
            operands, ArrayAttr{}, ArrayAttr{});
        if (preserveVPIMethodBindings)
          sim::set<sim::metadata::VpiResolutionNet>(
              call, resolverBuilder.getI64IntegerAttr(net.getId()));
        resolved = call.getResult(0);
      }
      for (Value netHandle : netHandles)
        sim::SimNetWriteOp::create(resolverBuilder, net.getLoc(), netHandle,
                                   resolved);
      if (driverHandles.empty()) {
        sim::SimReturnOp::create(resolverBuilder, net.getLoc(), ValueRange{});
      } else if (driverHandles.size() == 1) {
        sim::SimSuspendChangeOp::create(
            resolverBuilder, net.getLoc(), driverHandles.front(), ValueRange{},
            schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
      } else {
        SmallVector<int32_t> edges(driverHandles.size(),
                                   static_cast<int32_t>(sim::EdgeKind::Change));
        sim::SimSuspendAnyOp::create(
            resolverBuilder, net.getLoc(), driverHandles,
            resolverBuilder.getDenseI32ArrayAttr(edges),
            schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
      }
      generatedUnits.push_back({semanticRoot, codeUnitID,
                                sim::EntryKind::Continuous, symbol, hierarchy,
                                resolver, ObserverResult::None});

      if (mixedDriverRegions) {
        std::string reactiveHierarchy =
            (net.getHierarchicalName().value_or(StringRef{"$user_net"}) +
             ".$resolution.reactive")
                .str();
        uint64_t reactiveCodeUnitID = stableCodeUnitID(reactiveHierarchy);
        if (reactiveCodeUnitID == rootCodeUnitID ||
            llvm::any_of(units,
                         [&](const PreparedUnit &unit) {
                           return unit.id == reactiveCodeUnitID;
                         }) ||
            llvm::any_of(generatedUnits, [&](const PreparedUnit &unit) {
              return unit.id == reactiveCodeUnitID;
            })) {
          net.emitError() << "stable code-unit ID collision for '"
                          << reactiveHierarchy << "'";
          invalid = true;
          continue;
        }

        auto reactiveResolver = cast<sim::SimFuncOp>(builder.clone(*resolver));
        std::string reactiveSymbol =
            (Twine("__talos_user_net_resolver_") + Twine(generatedOrdinal++))
                .str();
        reactiveResolver.setSymName(reactiveSymbol);
        reactiveResolver->setAttr(
            "code_unit_id", builder.getI64IntegerAttr(reactiveCodeUnitID));
        reactiveResolver->setAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Reactive));
        sim::set<sim::metadata::HierarchicalName>(
            reactiveResolver, builder.getStringAttr(reactiveHierarchy));
        sim::SimCodeUnitDeclOp::create(
            builder, net.getLoc(), reactiveCodeUnitID, net.getScopeId(),
            sim::EntryKind::Continuous,
            builder.getStringAttr(reactiveHierarchy),
            builder.getStringAttr("user-defined net resolution"), UnitAttr{});

        Block *reactiveLoop = &reactiveResolver.getBody().back();
        if (reactiveLoop->empty()) {
          reactiveResolver.emitError()
              << "cloned reactive resolver has no suspension";
          invalid = true;
          continue;
        }
        reactiveLoop->back().erase();
        SmallVector<Value> reactiveHandles;
        Block &reactiveEntry = reactiveResolver.getBody().front();
        for (unsigned index = 0; index != drivers.size(); ++index)
          if (reactiveDriverIDs.contains(componentDrivers[index].getId()))
            reactiveHandles.push_back(
                reactiveEntry.getArgument(index + 1 + members.size()));
        OpBuilder reactiveBuilder = OpBuilder::atBlockEnd(reactiveLoop);
        if (reactiveHandles.size() == 1) {
          sim::SimSuspendChangeOp::create(reactiveBuilder, net.getLoc(),
                                          reactiveHandles.front(), ValueRange{},
                                          schedule::ContinuationSiteAttr{},
                                          sim::EventRegionAttr{}, reactiveLoop);
        } else {
          SmallVector<int32_t> edges(
              reactiveHandles.size(),
              static_cast<int32_t>(sim::EdgeKind::Change));
          sim::SimSuspendAnyOp::create(
              reactiveBuilder, net.getLoc(), reactiveHandles,
              reactiveBuilder.getDenseI32ArrayAttr(edges),
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{},
              reactiveLoop);
        }
        generatedUnits.push_back({semanticRoot, reactiveCodeUnitID,
                                  sim::EntryKind::Continuous, reactiveSymbol,
                                  reactiveHierarchy, reactiveResolver,
                                  ObserverResult::None});
      }
    }
    llvm::append_range(units, generatedUnits);
  }
  if (invalid)
    return abort();

  // Timer-skew helpers are sibling code units, so inventory and materialize
  // them here in the serial module pass. The nested per-function lowering is
  // deliberately limited to its own body and may only consume these frozen
  // symbols (MLIR pass isolation and symbol-table mutation rules).
  {
    llvm::StringSet<> functionSymbols;
    llvm::DenseSet<uint64_t> codeUnitIDs;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      if (!functionSymbols.insert(function.getSymName()).second) {
        function.emitError("duplicate prepared code-unit symbol");
        invalid = true;
      }
      if (auto id = function.getCodeUnitId();
          id && !codeUnitIDs.insert(*id).second) {
        function.emitError("duplicate prepared stable code-unit ID");
        invalid = true;
      }
    }
    llvm::DenseSet<uint64_t> declarationIDs;
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
      if (!declarationIDs.insert(declaration.getId()).second) {
        declaration.emitError("duplicate stable code-unit declaration ID");
        invalid = true;
      }
      codeUnitIDs.insert(declaration.getId());
    }
    if (invalid)
      return abort();

    OpBuilder helperBuilder = OpBuilder::atBlockEnd(&design.getBody().front());
    for (PreparedUnit &unit : units) {
      sim::SimFuncOp coordinator = unit.function;
      if (!coordinator ||
          !sim::has<sim::metadata::TimingTimerStorage>(coordinator))
        continue;
      Location location = getSemanticLocation(unit.source);
      std::string helperSymbol =
          (coordinator.getSymName() + ".$timing_timer").str();
      std::string helperHierarchy = helperSymbol;
      uint64_t helperCodeUnit = stableCodeUnitID(helperHierarchy);
      if (!functionSymbols.insert(helperSymbol).second ||
          !codeUnitIDs.insert(helperCodeUnit).second) {
        emitError(location)
            << "timer timing-check helper symbol or stable code-unit ID "
               "collides for '"
            << helperHierarchy << "'";
        invalid = true;
        continue;
      }
      sim::SimCodeUnitDeclOp parentDeclaration =
          codeUnitDeclarations.lookup(unit.source);
      if (!parentDeclaration) {
        emitError(location)
            << "timer timing-check coordinator has no code-unit declaration";
        invalid = true;
        continue;
      }
      sim::SimCodeUnitDeclOp::create(
          helperBuilder, location, helperCodeUnit,
          parentDeclaration.getScopeId(), sim::EntryKind::Always,
          helperBuilder.getStringAttr(helperHierarchy),
          helperBuilder.getStringAttr("timing-check timer maturity helper"),
          helperBuilder.getUnitAttr());

      Type contextType = sim::ContextType::get(context);
      Type eventType = sim::EventType::get(context);
      Type signalType = sim::RefType::get(context, helperBuilder.getI1Type());
      SmallVector<Type> inputs{contextType, eventType, signalType};
      SmallVector<DictionaryAttr> argumentAttrs{
          captureMetadata(helperBuilder, sim::CaptureKind::Context),
          captureMetadata(helperBuilder, sim::CaptureKind::Formal),
          captureMetadata(helperBuilder, sim::CaptureKind::Formal)};
      SmallVector<NamedAttribute> attrs{
          helperBuilder.getNamedAttr(
              "code_unit_id", helperBuilder.getI64IntegerAttr(helperCodeUnit)),
          helperBuilder.getNamedAttr("internal", helperBuilder.getUnitAttr()),
          sim::named<sim::metadata::SkewDeadlineHelper>(
              helperBuilder.getUnitAttr()),
          helperBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(context, sim::EventRegion::Reactive)),
          helperBuilder.getNamedAttr("domain", coordinator.getDomainAttr()),
          sim::named<sim::metadata::HierarchicalName>(
              helperBuilder.getStringAttr(helperHierarchy))};
      sim::SimFuncOp helper = sim::SimFuncOp::create(
          helperBuilder, location, helperSymbol,
          FunctionType::get(context, inputs, TypeRange{}),
          sim::EntryKind::Always, attrs, argumentAttrs);
      SymbolTable::setSymbolVisibility(helper,
                                       SymbolTable::Visibility::Private);

      Block &entry = helper.getBody().front();
      Block *wait = new Block();
      Block *publish = new Block();
      helper.getBody().push_back(wait);
      helper.getBody().push_back(publish);
      OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
      cf::BranchOp::create(entryBuilder, location, wait);
      OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
      sim::SimSuspendEventOp::create(
          waitBuilder, location, entry.getArgument(1), ValueRange{},
          schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr::get(context, sim::EventRegion::Reactive),
          publish);
      OpBuilder publishBuilder = OpBuilder::atBlockEnd(publish);
      Value oldSignal = sim::SimRefLoadOp::create(publishBuilder, location,
                                                  publishBuilder.getI1Type(),
                                                  entry.getArgument(2));
      Value one = arith::ConstantOp::create(publishBuilder, location,
                                            publishBuilder.getI1Type(),
                                            publishBuilder.getBoolAttr(true));
      Value nextSignal =
          arith::XOrIOp::create(publishBuilder, location, oldSignal, one);
      // IEEE 1800-2017 31.4.2/.3: the delayed event matures in Re-NBA; this
      // once-spawned Reactive helper publishes only a private scalar, leaving
      // the exact coordinator to decide expiry after all producer regions.
      sim::SimRefStoreOp::create(publishBuilder, location, nextSignal,
                                 entry.getArgument(2));
      cf::BranchOp::create(publishBuilder, location, wait);
      sim::mark<sim::metadata::Lowered>(helper);
      sim::set<sim::metadata::TimingTimerHelper>(
          coordinator, FlatSymbolRefAttr::get(context, helper.getSymName()));
    }

    for (auto &terminal : negativeTimingTerminals) {
      if (terminal.delayTicks == 0)
        continue;
      Location location = module.getLoc();
      std::string identity =
          (Twine("negative-timing-delay|") +
           Twine(static_cast<unsigned>(terminal.source.kind)) + "|" +
           Twine(terminal.source.id) + "|" + Twine(terminal.delayTicks))
              .str();
      std::string monitorSymbol = (Twine("__talos_negative_timing_monitor_") +
                                   Twine(terminal.delayedStorage))
                                      .str();
      std::string commitSymbol = monitorSymbol + ".$commit";
      uint64_t monitorID = stableCodeUnitID(identity + "|monitor");
      uint64_t commitID = stableCodeUnitID(identity + "|commit");
      if (!functionSymbols.insert(monitorSymbol).second ||
          !codeUnitIDs.insert(monitorID).second ||
          (terminal.delayTicks > 0 &&
           (!functionSymbols.insert(commitSymbol).second ||
            !codeUnitIDs.insert(commitID).second))) {
        emitError(location)
            << "negative timing-check delayed monitor symbol or stable "
               "code-unit ID collides for '"
            << terminal.sourcePath << "'";
        invalid = true;
        continue;
      }
      terminal.monitorSymbol = monitorSymbol;
      sim::SimCodeUnitDeclOp::create(
          helperBuilder, location, monitorID, terminal.source.scopeId,
          sim::EntryKind::Always, helperBuilder.getStringAttr(monitorSymbol),
          helperBuilder.getStringAttr("negative timing-check delayed monitor"),
          helperBuilder.getUnitAttr());
      if (terminal.delayTicks > 0)
        sim::SimCodeUnitDeclOp::create(
            helperBuilder, location, commitID, terminal.source.scopeId,
            sim::EntryKind::Fork, helperBuilder.getStringAttr(commitSymbol),
            helperBuilder.getStringAttr("negative timing-check delayed commit"),
            helperBuilder.getUnitAttr());

      Type contextType = sim::ContextType::get(context);
      Type valueType = terminal.source.type;
      SmallVector<NamedAttribute> commonAttrs{
          helperBuilder.getNamedAttr("internal", helperBuilder.getUnitAttr()),
          helperBuilder.getNamedAttr(
              "home_region",
              sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
          helperBuilder.getNamedAttr(
              "domain", sim::ExecutionDomainAttr::get(
                            context, sim::ExecutionDomain::Design))};

      sim::SimFuncOp commit;
      if (terminal.delayTicks > 0) {
        SmallVector<NamedAttribute> commitAttrs(commonAttrs);
        commitAttrs.push_back(
            sim::named<sim::metadata::NegativeTimingDelayCommit>(
                helperBuilder.getUnitAttr()));
        commitAttrs.push_back(helperBuilder.getNamedAttr(
            "code_unit_id", helperBuilder.getI64IntegerAttr(commitID)));
        commitAttrs.push_back(sim::named<sim::metadata::HierarchicalName>(
            helperBuilder.getStringAttr(commitSymbol)));
        SmallVector<DictionaryAttr> commitArgAttrs{
            captureMetadata(helperBuilder, sim::CaptureKind::Context),
            captureMetadata(helperBuilder, sim::CaptureKind::Value)};
        commit = sim::SimFuncOp::create(
            helperBuilder, location, commitSymbol,
            FunctionType::get(context, TypeRange{contextType, valueType},
                              TypeRange{}),
            sim::EntryKind::Fork, commitAttrs, commitArgAttrs);
        SymbolTable::setSymbolVisibility(commit,
                                         SymbolTable::Visibility::Private);
        Block &commitEntry = commit.getBody().front();
        Block *publish = new Block();
        publish->addArgument(valueType, location);
        commit.getBody().push_back(publish);
        OpBuilder commitBuilder = OpBuilder::atBlockEnd(&commitEntry);
        Value delay = sim::SimTimeConstantOp::create(
            commitBuilder, location, sim::TimeType::get(context),
            commitBuilder.getI64IntegerAttr(terminal.delayTicks));
        sim::SimSuspendDelayOp::create(
            commitBuilder, location, delay, schedule::TimingSiteAttr{},
            ValueRange{commitEntry.getArgument(1)},
            schedule::ContinuationSiteAttr{},
            sim::EventRegionAttr::get(context, sim::EventRegion::Active),
            publish);
        OpBuilder publishBuilder = OpBuilder::atBlockEnd(publish);
        Value delayed = sim::SimContextStorageOp::create(
            publishBuilder, location, sim::RefType::get(context, valueType),
            commitEntry.getArgument(0),
            publishBuilder.getI64IntegerAttr(terminal.delayedStorage));
        sim::SimRefStoreOp::create(publishBuilder, location,
                                   publish->getArgument(0), delayed);
        sim::SimReturnOp::create(publishBuilder, location, ValueRange{});
        sim::mark<sim::metadata::Lowered>(commit);
      }

      SmallVector<NamedAttribute> monitorAttrs(commonAttrs);
      monitorAttrs.push_back(
          sim::named<sim::metadata::NegativeTimingDelayMonitor>(
              helperBuilder.getUnitAttr()));
      monitorAttrs.push_back(helperBuilder.getNamedAttr(
          "code_unit_id", helperBuilder.getI64IntegerAttr(monitorID)));
      monitorAttrs.push_back(sim::named<sim::metadata::HierarchicalName>(
          helperBuilder.getStringAttr(monitorSymbol)));
      Type sourceHandleType = terminal.source.kind == DescriptorInfo::Kind::Net
                                  ? Type(sim::NetType::get(context, valueType))
                                  : Type(sim::RefType::get(context, valueType));
      SmallVector<DictionaryAttr> monitorArgAttrs{
          captureMetadata(helperBuilder, sim::CaptureKind::Context),
          captureMetadata(helperBuilder,
                          terminal.source.kind == DescriptorInfo::Kind::Net
                              ? sim::CaptureKind::Net
                              : sim::CaptureKind::Storage,
                          terminal.source.id)};
      sim::SimFuncOp monitor = sim::SimFuncOp::create(
          helperBuilder, location, monitorSymbol,
          FunctionType::get(context, TypeRange{contextType, sourceHandleType},
                            TypeRange{}),
          sim::EntryKind::Always, monitorAttrs, monitorArgAttrs);
      SymbolTable::setSymbolVisibility(monitor,
                                       SymbolTable::Visibility::Private);
      Block &monitorEntry = monitor.getBody().front();
      Block *wait = new Block();
      Block *changed = new Block();
      monitor.getBody().push_back(wait);
      monitor.getBody().push_back(changed);
      OpBuilder monitorBuilder = OpBuilder::atBlockEnd(&monitorEntry);
      Value source = monitorEntry.getArgument(1);
      cf::BranchOp::create(monitorBuilder, location, wait);
      OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
      sim::SimSuspendChangeOp::create(
          waitBuilder, location, source, ValueRange{},
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, changed);
      OpBuilder changedBuilder = OpBuilder::atBlockEnd(changed);
      Value current = terminal.source.kind == DescriptorInfo::Kind::Net
                          ? Value(sim::SimNetReadOp::create(
                                changedBuilder, location, valueType, source))
                          : Value(sim::SimRefLoadOp::create(
                                changedBuilder, location, valueType, source));
      if (commit) {
        sim::SimSpawnOp transportSpawn = sim::SimSpawnOp::create(
            changedBuilder, location, commit.getSymNameAttr(),
            ValueRange{monitorEntry.getArgument(0), current}, ArrayAttr{},
            ArrayAttr{});
        sim::mark<sim::metadata::NegativeTimingTransportActivation>(
            transportSpawn);
      } else {
        // IEEE 1800-2017 31.9.1: a zero transport delay is part of the same
        // Active-region fixpoint.  Publishing directly avoids an artificial
        // zero-delay child and preserves same-slot event cohort ordering.
        Value delayed = sim::SimContextStorageOp::create(
            changedBuilder, location, sim::RefType::get(context, valueType),
            monitorEntry.getArgument(0),
            changedBuilder.getI64IntegerAttr(terminal.delayedStorage));
        sim::SimRefStoreOp::create(changedBuilder, location, current, delayed);
      }
      cf::BranchOp::create(changedBuilder, location, wait);
      sim::mark<sim::metadata::Lowered>(monitor);
    }
  }
  if (invalid)
    return abort();

  OpBuilder rootBuilder =
      OpBuilder::atBlockEnd(&rootInitializer.getBody().front());
  Value simContext = rootInitializer.getBody().front().getArgument(0);

  // IEEE 1800-2017 6.17: an event variable declared without an initial value
  // "is initialized to a new synchronization object". A scalar event variable
  // owns an event descriptor, but the events inside an unpacked array or
  // struct live in ordinary storage, whose slots start as the same null
  // handle -- triggering one element would then wake the waiters of every
  // other. Give each slot its own object before any process starts.
  {
    std::function<void(Value, Type, SmallVectorImpl<int64_t> &)>
        initializeEvents = [&](Value storage, Type type,
                               SmallVectorImpl<int64_t> &indices) {
          Location loc = rootInitializer.getLoc();
          if (isa<sim::EventType>(type)) {
            Value slot = storage;
            if (!indices.empty())
              slot = sim::SimRefSubelementOp::create(
                  rootBuilder, loc, sim::RefType::get(context, type), storage,
                  rootBuilder.getDenseI64ArrayAttr(indices));
            Value event = sim::SimEventCreateOp::create(
                rootBuilder, loc, sim::EventType::get(context));
            sim::SimRefStoreOp::create(rootBuilder, loc, event, slot);
            return;
          }
          if (!sim::isAggregateType(type))
            return;
          unsigned count = sim::getAggregateNumElements(type);
          for (unsigned index = 0; index != count; ++index) {
            indices.push_back(index);
            initializeEvents(storage, sim::getAggregateElementType(type, index),
                             indices);
            indices.pop_back();
          }
        };
    // Walk the emitted declarations rather than the descriptor map: their IR
    // order is stable, and only design-lifetime storage is elaborated here.
    for (sim::SimStorageDeclOp declaration :
         design.getBody().front().getOps<sim::SimStorageDeclOp>()) {
      Type type = declaration.getType();
      if ((declaration.getLifetime() != sim::Lifetime::Design &&
           declaration.getLifetime() != sim::Lifetime::Static) ||
          !typeContainsEvent(type))
        continue;
      // An explicit scalar initializer supplies either an alias or null. It
      // does not create a fresh synchronization object first (6.17), and the
      // marked initializer function runs below before any process is spawned.
      if (isa<sim::EventType>(type) &&
          sim::has<sim::metadata::EventExplicitInitializer>(declaration))
        continue;
      Value storage = sim::SimContextStorageOp::create(
          rootBuilder, rootInitializer.getLoc(),
          sim::RefType::get(context, type), simContext,
          rootBuilder.getI64IntegerAttr(declaration.getId()));
      SmallVector<int64_t> indices;
      initializeEvents(storage, type, indices);
    }
  }
  auto materializeRootOperands =
      [&](PreparedUnit &unit, OpBuilder &bindingBuilder,
          Value bindingContext) -> FailureOr<SmallVector<Value>> {
    SmallVector<Value> operands{bindingContext};
    for (unsigned index = 1; index < unit.function.getNumArguments(); ++index) {
      DictionaryAttr attrs = unit.function.getArgAttrDict(index);
      auto kind = dyn_cast_or_null<sim::CaptureKindAttr>(
          attrs ? attrs.get(sim::metadata::CaptureKind::getNameStr())
                : Attribute{});
      auto descriptor = attrs ? attrs.getAs<IntegerAttr>(
                                    sim::metadata::DescriptorId::getNameStr())
                              : IntegerAttr{};
      if (!kind || !descriptor) {
        unit.function.emitError() << "root-invoked argument #" << index
                                  << " has no descriptor capture metadata";
        return failure();
      }
      uint64_t id = descriptor.getValue().getZExtValue();
      Type type = unit.function.getArgumentTypes()[index];
      Location loc = unit.function.getLoc();
      switch (kind.getValue()) {
      case sim::CaptureKind::Storage: {
        auto rootTypeAttr = attrs.getAs<TypeAttr>(
            sim::metadata::DescriptorRootType::getNameStr());
        Type contextType =
            rootTypeAttr
                ? Type(sim::RefType::get(context, rootTypeAttr.getValue()))
                : type;
        Value storage = sim::SimContextStorageOp::create(
                            bindingBuilder, loc, contextType, bindingContext,
                            bindingBuilder.getI64IntegerAttr(id))
                            .getResult();
        if (rootTypeAttr) {
          auto low = attrs.getAs<IntegerAttr>(
              sim::metadata::DescriptorLow::getNameStr());
          if (!low) {
            unit.function.emitError()
                << "view capture is missing its descriptor offset";
            return failure();
          }
          if (auto indices = attrs.getAs<DenseI64ArrayAttr>(
                  sim::metadata::DescriptorIndices::getNameStr())) {
            auto aggregateType = attrs.getAs<TypeAttr>(
                sim::metadata::DescriptorAggregateType::getNameStr());
            if (!aggregateType) {
              unit.function.emitError()
                  << "aggregate view capture is missing its result type";
              return failure();
            }
            Type resultType =
                sim::RefType::get(context, aggregateType.getValue());
            storage = sim::SimRefSubelementOp::create(
                          bindingBuilder, loc, resultType, storage, indices)
                          .getResult();
          }
          if (storage.getType() != type) {
            auto packedLow = attrs.getAs<IntegerAttr>(
                sim::metadata::DescriptorPackedLow::getNameStr());
            if (!packedLow) {
              unit.function.emitError()
                  << "packed view capture is missing its bit offset";
              return failure();
            }
            storage = sim::SimRefExtractOp::create(bindingBuilder, loc, type,
                                                   storage, packedLow)
                          .getResult();
          }
        }
        operands.push_back(storage);
        break;
      }
      case sim::CaptureKind::Net:
        operands.push_back(
            sim::SimContextNetOp::create(bindingBuilder, loc, type, bindingContext,
                                         bindingBuilder.getI64IntegerAttr(id))
                .getResult());
        break;
      case sim::CaptureKind::Driver:
        operands.push_back(
            sim::SimContextDriverOp::create(bindingBuilder, loc, type, bindingContext,
                                            bindingBuilder.getI64IntegerAttr(id))
                .getResult());
        break;
      case sim::CaptureKind::Event:
        operands.push_back(
            sim::SimContextEventOp::create(bindingBuilder, loc, type, bindingContext,
                                           bindingBuilder.getI64IntegerAttr(id))
                .getResult());
        break;
      case sim::CaptureKind::Context:
      case sim::CaptureKind::Formal:
      case sim::CaptureKind::Value:
        unit.function.emitError()
            << "root-invoked argument #" << index
            << " cannot be materialized by the root initializer";
        return failure();
      }
    }
    return operands;
  };

  for (PreparedUnit &unit : units) {
    if (unit.observerResult != ObserverResult::NetDelay)
      continue;
    if (preparedCaptures->mayRunForeignCode.contains(unit.source) ||
        preparedCaptures->mayPublishSchedulerState.contains(unit.source)) {
      emitError(getSemanticLocation(unit.source))
          << "a net delay evaluator must be read-only during net resolution";
      return abort();
    }
    Operation *netSource = unit.source->getParentOp();
    auto found = descriptors.find(getHierarchyName(netSource));
    if (found == descriptors.end() ||
        found->second.kind != DescriptorInfo::Kind::Net) {
      emitError(getSemanticLocation(netSource))
          << "runtime delay evaluator has no corresponding net";
      return abort();
    }
    const DescriptorInfo &net = found->second;
    Location location = getSemanticLocation(netSource);
    StringAttr symbol =
        builder.getStringAttr((Twine(unit.symbol) + "_binding").str());
    std::string hierarchy =
        (Twine(getHierarchyName(netSource)) + ".$delay_evaluator").str();
    uint64_t id = stableCodeUnitID(hierarchy);
    if (llvm::any_of(design.getBody().front().getOps<sim::SimCodeUnitDeclOp>(),
                     [&](auto declaration) { return declaration.getId() == id; })) {
      emitError(location) << "net delay evaluator code-unit identity collision";
      return abort();
    }
    OpBuilder evaluatorBuilder(unit.function);
    sim::SimCodeUnitDeclOp::create(
        evaluatorBuilder, location, id, net.scopeId, sim::EntryKind::Observer,
        evaluatorBuilder.getStringAttr(hierarchy),
        evaluatorBuilder.getStringAttr("net delay evaluator"),
        evaluatorBuilder.getUnitAttr());
    Type result = unit.function.getFunctionType().getResult(0);
    Type contextType = sim::ContextType::get(context);
    SmallVector<NamedAttribute> attrs{
        evaluatorBuilder.getNamedAttr("code_unit_id", evaluatorBuilder.getI64IntegerAttr(id)),
        evaluatorBuilder.getNamedAttr("internal", evaluatorBuilder.getUnitAttr()),
        evaluatorBuilder.getNamedAttr("home_region", unit.function.getHomeRegionAttr()),
        evaluatorBuilder.getNamedAttr("domain", unit.function.getDomainAttr()),
        sim::named<sim::metadata::HierarchicalName>(evaluatorBuilder.getStringAttr(hierarchy)),
        ::talos::schedule::named<::talos::schedule::Field::ObserverWidth>(
            evaluatorBuilder.getI32IntegerAttr(3 * 64)),
        ::talos::schedule::named<::talos::schedule::Field::ObserverFourState>(
            evaluatorBuilder.getBoolAttr(false))};
    auto evaluator = sim::SimFuncOp::create(
        evaluatorBuilder, location, symbol, FunctionType::get(context, contextType, result),
        sim::EntryKind::Observer, attrs,
        ArrayRef{captureMetadata(evaluatorBuilder, sim::CaptureKind::Context)});
    SymbolTable::setSymbolVisibility(evaluator, SymbolTable::Visibility::Private);
    sim::mark<sim::metadata::Lowered>(evaluator);
    Block &entry = evaluator.getBody().front();
    evaluatorBuilder.setInsertionPointToEnd(&entry);
    auto operands =
        materializeRootOperands(unit, evaluatorBuilder, entry.getArgument(0));
    if (failed(operands))
      return abort();
    auto call = sim::SimCallOp::create(
        evaluatorBuilder, location, TypeRange{result},
        FlatSymbolRefAttr::get(context, unit.symbol), *operands, ArrayAttr{}, ArrayAttr{});
    sim::SimReturnOp::create(evaluatorBuilder, location, call.getResults());
    Value target = sim::SimContextNetOp::create(
        rootBuilder, location, sim::NetType::get(context, net.type), simContext,
        rootBuilder.getI64IntegerAttr(net.id));
    sim::SimNetAttachDelayEvaluatorOp::create(
        rootBuilder, location, simContext, target, FlatSymbolRefAttr::get(symbol),
        rootBuilder.getI64IntegerAttr(id));
  }

  // Design variable and static class-property initializers are zero-time
  // private functions. Run all of them before creating any process so initial
  // blocks observe fully initialized static state.
  for (PreparedUnit &unit : units) {
    auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(unit.source);
    bool initializer = isa<semantic::SVVariableSymbolOp>(unit.source) ||
                       (property && property.getLifetime() ==
                                        semantic::SVVariableLifetime::Static);
    if (!initializer)
      continue;
    FailureOr<SmallVector<Value>> operands =
        materializeRootOperands(unit, rootBuilder, simContext);
    if (failed(operands))
      return abort();
    Value initializationActivation =
        sim::SimRandomInitializationEnterOp::create(
            rootBuilder, unit.function.getLoc(), simContext,
            rootBuilder.getI64IntegerAttr(
                scopes.lookupInitializationRandomScope(unit.source)));
    sim::SimCallOp::create(rootBuilder, unit.function.getLoc(), TypeRange{},
                           FlatSymbolRefAttr::get(context, unit.symbol),
                           *operands, ArrayAttr{}, ArrayAttr{});
    sim::SimRandomInitializationLeaveOp::create(
        rootBuilder, unit.function.getLoc(), simContext,
        initializationActivation);
  }

  // Initialize every implicit delayed copy after static variable
  // initialization but before any timing coordinator can subscribe.  The
  // once-spawned monitor then transports only real source publications; its
  // initialization cannot manufacture a Clause 31 timing occurrence.
  for (const auto &terminal : negativeTimingTerminals) {
    if (terminal.delayTicks == 0)
      continue;
    Type valueType = terminal.source.type;
    Type sourceHandleType = terminal.source.kind == DescriptorInfo::Kind::Net
                                ? Type(sim::NetType::get(context, valueType))
                                : Type(sim::RefType::get(context, valueType));
    Value source =
        terminal.source.kind == DescriptorInfo::Kind::Net
            ? Value(sim::SimContextNetOp::create(
                  rootBuilder, module.getLoc(), sourceHandleType, simContext,
                  rootBuilder.getI64IntegerAttr(terminal.source.id)))
            : Value(sim::SimContextStorageOp::create(
                  rootBuilder, module.getLoc(), sourceHandleType, simContext,
                  rootBuilder.getI64IntegerAttr(terminal.source.id)));
    Value initial = terminal.source.kind == DescriptorInfo::Kind::Net
                        ? Value(sim::SimNetReadOp::create(
                              rootBuilder, module.getLoc(), valueType, source))
                        : Value(sim::SimRefLoadOp::create(
                              rootBuilder, module.getLoc(), valueType, source));
    Value delayed = sim::SimContextStorageOp::create(
        rootBuilder, module.getLoc(), sim::RefType::get(context, valueType),
        simContext, rootBuilder.getI64IntegerAttr(terminal.delayedStorage));
    sim::SimRefStoreOp::create(rootBuilder, module.getLoc(), initial, delayed);
    sim::SimSpawnOp::create(
        rootBuilder, module.getLoc(),
        FlatSymbolRefAttr::get(context, terminal.monitorSymbol),
        ValueRange{simContext, source}, ArrayAttr{}, ArrayAttr{});
  }

  auto spawnRootUnit = [&](PreparedUnit &unit) -> LogicalResult {
    FailureOr<SmallVector<Value>> operands =
        materializeRootOperands(unit, rootBuilder, simContext);
    if (failed(operands))
      return failure();
    Value initializationActivation =
        sim::SimRandomInitializationEnterOp::create(
            rootBuilder, unit.function.getLoc(), simContext,
            rootBuilder.getI64IntegerAttr(
                scopes.lookupInitializationRandomScope(unit.source)));
    sim::SimSpawnOp::create(rootBuilder, unit.function.getLoc(),
                            sim::ProcessType::get(context),
                            FlatSymbolRefAttr::get(context, unit.symbol),
                            *operands, ArrayAttr{}, ArrayAttr{});
    sim::SimRandomInitializationLeaveOp::create(
        rootBuilder, unit.function.getLoc(), simContext,
        initializationActivation);
    return success();
  };
  auto isRootSpawned = [](const PreparedUnit &unit) {
    return unit.entryKind != sim::EntryKind::Function &&
           unit.entryKind != sim::EntryKind::Task &&
           unit.entryKind != sim::EntryKind::Observer;
  };
  // The statement an always procedure reaches first, looking through the
  // begin-end blocks that only group what follows.
  std::function<Operation *(Operation *)> leadingStatement =
      [&](Operation *statement) -> Operation * {
    if (!isa<semantic::SVBlockStatementOp, semantic::SVStatementListOp>(
            statement))
      return statement;
    SmallVector<Operation *> children = getChildren(statement);
    if (children.empty())
      return nullptr;
    return leadingStatement(children.front());
  };
  // IEEE 1800-2017 9.2.2.1: "If an always procedure has no control for
  // simulation time to advance, it will create a simulation deadlock
  // condition." Such a procedure does not start by waiting -- it runs its body
  // the moment it is spawned -- so putting it ahead of the continuous drivers
  // would let it read a net before any driver had propagated, where 6.5 makes
  // "the resultant value of multiple drivers ... determined by the resolution
  // function of the net type". A clocking-event or sequence-endpoint monitor
  // carries no procedural block of its own and always begins at its event
  // control.
  auto startsByWaiting = [&](const PreparedUnit &unit) {
    if (unit.entryKind != sim::EntryKind::Always &&
        unit.entryKind != sim::EntryKind::AlwaysFF)
      return false;
    auto procedure = dyn_cast<semantic::SVProceduralBlockSymbolOp>(unit.source);
    if (!procedure)
      return true;
    SmallVector<Operation *> body = getChildren(procedure);
    if (body.empty())
      return false;
    Operation *leading = leadingStatement(body.front());
    return leading && isa<semantic::SVTimedStatementOp>(leading);
  };
  auto hasDeferredTimeZeroActivation = [](const PreparedUnit &unit) {
    return unit.entryKind == sim::EntryKind::AlwaysComb ||
           unit.entryKind == sim::EntryKind::AlwaysLatch;
  };
  // IEEE 1800-2017 4.9.1: a continuous assignment process "is also evaluated at
  // time zero in order to propagate constant values. This includes implicit
  // continuous assignments inferred from port connections." A driver whose
  // source is constant never transitions afterwards, so this time-zero
  // evaluation is the only one it gets; ordering it after an initial process
  // that reads the driven net leaves that read observing the net's default
  // value forever.
  auto propagatesConstantsAtTimeZero = [](const PreparedUnit &unit) {
    return unit.entryKind == sim::EntryKind::Continuous ||
           unit.entryKind == sim::EntryKind::PortInitialize ||
           unit.entryKind == sim::EntryKind::PortInput ||
           unit.entryKind == sim::EntryKind::PortOutput;
  };
  auto initializesEventInput = [](const PreparedUnit &unit) {
    if (unit.entryKind != sim::EntryKind::PortInput &&
        unit.entryKind != sim::EntryKind::PortInitialize)
      return false;
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit.source);
    return connection &&
           connection.getDirection() == semantic::SVArgumentDirection::In &&
           isa<semantic::EventType>(connection.getFormalType());
  };
  auto isComputedEventInput = [&](const PreparedUnit &unit) {
    if (!initializesEventInput(unit))
      return false;
    auto connection = cast<semantic::SVPortConnectionOp>(unit.source);
    Operation *actual = getSingleRegionRoot(connection.getActual());
    return !isa_and_nonnull<semantic::SVNamedValueExpressionOp,
                            semantic::SVHierarchicalValueExpressionOp>(actual);
  };

  // Establish explicit always-process sensitivities before initial processes
  // can trigger events or mutate their watched values. This deterministic
  // Active-region order prevents a source-order race from losing an event
  // before an `always @(event)` has suspended. An always process that is left
  // out of that first group carries the reason on its function, so the compute
  // graph does not order it ahead of the initial procedures it now follows.
  SmallVector<PreparedUnit *> earlyEventInputs;
  SmallVector<PreparedUnit *> computedEventInputs;
  for (PreparedUnit &unit : units) {
    if (isRootSpawned(unit) && initializesEventInput(unit)) {
      earlyEventInputs.push_back(&unit);
      if (isComputedEventInput(unit))
        computedEventInputs.push_back(&unit);
    }
    if (isRootSpawned(unit) && sim::isStartupEntryKind(unit.entryKind) &&
        !startsByWaiting(unit) && !propagatesConstantsAtTimeZero(unit))
      ::talos::schedule::set<sim::startupWithoutSuspensionAttrName>(
          unit.function, UnitAttr::get(context));
  }
  if (!earlyEventInputs.empty()) {
    llvm::StringMap<unsigned> producerByPath;
    for (auto [index, unit] : llvm::enumerate(earlyEventInputs)) {
      auto connection = cast<semantic::SVPortConnectionOp>(unit->source);
      StringRef internal = connection.getInternalPath().value_or(StringRef{});
      if (internal.empty() ||
          !producerByPath.try_emplace(internal, index).second) {
        emitError(getSemanticLocation(connection))
            << "cell-backed event input port has no unique destination";
        return abort();
      }
    }
    SmallVector<SmallVector<unsigned>> dependents(earlyEventInputs.size());
    SmallVector<unsigned> dependencyCounts(earlyEventInputs.size());
    for (auto [consumer, unit] : llvm::enumerate(earlyEventInputs)) {
      auto connection = cast<semantic::SVPortConnectionOp>(unit->source);
      Operation *actual = getSingleRegionRoot(connection.getActual());
      StringRef path;
      if (auto named =
              dyn_cast_or_null<semantic::SVNamedValueExpressionOp>(actual))
        path = named.getReferencedPath();
      else if (auto hierarchical =
                   dyn_cast_or_null<semantic::SVHierarchicalValueExpressionOp>(
                       actual))
        path = hierarchical.getReferencedPath();
      else if (auto member =
                   dyn_cast_or_null<semantic::SVMemberAccessExpressionOp>(
                       actual))
        path = member.getReferencedPath();
      llvm::StringSet<> visited;
      while (!path.empty() && visited.insert(path).second) {
        auto producer = producerByPath.find(path);
        if (producer != producerByPath.end()) {
          dependents[producer->second].push_back(consumer);
          ++dependencyCounts[consumer];
          break;
        }
        auto alias = portAliases.aliases.find(path);
        if (alias == portAliases.aliases.end())
          break;
        path = alias->second;
      }
    }
    SmallVector<unsigned> ready;
    for (auto [index, count] : llvm::enumerate(dependencyCounts))
      if (count == 0)
        ready.push_back(index);
    SmallVector<PreparedUnit *> ordered;
    for (size_t cursor = 0; cursor != ready.size(); ++cursor) {
      unsigned producer = ready[cursor];
      ordered.push_back(earlyEventInputs[producer]);
      for (unsigned consumer : dependents[producer])
        if (--dependencyCounts[consumer] == 0)
          ready.push_back(consumer);
    }
    if (ordered.size() != earlyEventInputs.size()) {
      emitError(getSemanticLocation(earlyEventInputs.front()->source))
          << "cell-backed event input port dependency is cyclic";
      return abort();
    }
    earlyEventInputs = std::move(ordered);
  }
  // Event controls capture the handle held by their event expression when
  // they suspend. Publish every cell-backed input's initial handle before an
  // `always @(formal)` can capture the formal's fresh local event instead.
  llvm::SmallPtrSet<PreparedUnit *, 16> featureSpawned;
  if (computedEventInputs.empty()) {
    for (PreparedUnit *unit : earlyEventInputs)
      if (failed(spawnRootUnit(*unit)))
        return abort();
    for (PreparedUnit &unit : units)
      if (isRootSpawned(unit) && startsByWaiting(unit))
        if (failed(spawnRootUnit(unit)))
          return abort();
  } else {
    ::talos::schedule::set<sim::computedEventStartupAttrName>(
        design, UnitAttr::get(context));
    llvm::DenseMap<PreparedUnit *, unsigned> unitOrder;
    for (auto [index, unit] : llvm::enumerate(units))
      unitOrder[&unit] = index;

    // Whole ref/input aliases are the same event cell regardless of spelling.
    // Canonicalize them bidirectionally so producer and consumer paths meet.
    llvm::StringMap<SmallVector<std::string, 2>> aliasNeighbors;
    for (const auto &[path, target] : portAliases.aliases) {
      auto view = portAliases.refViews.find(path);
      if (view != portAliases.refViews.end() &&
          (!view->second.identity || view->second.offset != 0 ||
           view->second.packedOffset != 0 || !view->second.indices.empty()))
        continue;
      aliasNeighbors[path].push_back(target);
      aliasNeighbors[target].push_back(path.str());
    }
    llvm::StringMap<std::string> canonicalPaths;
    auto canonicalPath = [&](StringRef input) -> std::string {
      if (auto found = canonicalPaths.find(input);
          found != canonicalPaths.end())
        return found->second;
      llvm::StringSet<> visited;
      SmallVector<std::string> pending{input.str()};
      std::string canonical = input.str();
      for (size_t cursor = 0; cursor != pending.size(); ++cursor) {
        StringRef path = pending[cursor];
        if (!visited.insert(path).second)
          continue;
        if (path.compare(canonical) < 0)
          canonical = path.str();
        if (auto found = aliasNeighbors.find(path);
            found != aliasNeighbors.end())
          llvm::append_range(pending, found->second);
      }
      for (StringRef path : visited.keys())
        canonicalPaths[path] = canonical;
      return canonical;
    };

    llvm::StringMap<SmallVector<PreparedUnit *, 1>> producersByPath;
    auto addProducer = [&](StringRef path, PreparedUnit *producer) {
      if (path.empty())
        return;
      auto &producers = producersByPath[canonicalPath(path)];
      if (!llvm::is_contained(producers, producer))
        producers.push_back(producer);
    };
    for (PreparedUnit &unit : units) {
      if (!isRootSpawned(unit) || !propagatesConstantsAtTimeZero(unit))
        continue;
      if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit.source);
          connection &&
          connection.getDirection() == semantic::SVArgumentDirection::In)
        addProducer(connection.getInternalPath().value_or(StringRef{}), &unit);
      for (const auto &path : unitWrittenCaptures[unit.source])
        addProducer(path.getKey(), &unit);
    }

    llvm::SmallPtrSet<PreparedUnit *, 16> allEventInputs(
        earlyEventInputs.begin(), earlyEventInputs.end());
    llvm::SmallPtrSet<PreparedUnit *, 16> computedEventSet(
        computedEventInputs.begin(), computedEventInputs.end());
    llvm::SmallPtrSet<PreparedUnit *, 16> featureEventInputs(
        computedEventInputs.begin(), computedEventInputs.end());
    llvm::StringMap<PreparedUnit *> eventProducerByPath;
    for (PreparedUnit *unit : earlyEventInputs) {
      auto connection = cast<semantic::SVPortConnectionOp>(unit->source);
      StringRef internal = connection.getInternalPath().value_or(StringRef{});
      if (!internal.empty())
        eventProducerByPath[canonicalPath(internal)] = unit;
    }
    llvm::DenseMap<PreparedUnit *, SmallVector<PreparedUnit *>>
        featureDependents;
    for (PreparedUnit *consumer : earlyEventInputs) {
      if (isComputedEventInput(*consumer))
        continue;
      auto connection = cast<semantic::SVPortConnectionOp>(consumer->source);
      Operation *actual = getSingleRegionRoot(connection.getActual());
      auto path = actual ? actual->getAttrOfType<StringAttr>("referenced_path")
                         : StringAttr{};
      if (!path)
        continue;
      auto producer = eventProducerByPath.find(canonicalPath(path.getValue()));
      if (producer != eventProducerByPath.end())
        featureDependents[producer->second].push_back(consumer);
    }
    SmallVector<PreparedUnit *> featureWorklist(featureEventInputs.begin(),
                                                featureEventInputs.end());
    while (!featureWorklist.empty()) {
      PreparedUnit *producer = featureWorklist.pop_back_val();
      for (PreparedUnit *consumer : featureDependents.lookup(producer))
        if (featureEventInputs.insert(consumer).second)
          featureWorklist.push_back(consumer);
    }

    llvm::SmallPtrSet<PreparedUnit *, 32> startupSet;
    startupSet.insert(featureEventInputs.begin(), featureEventInputs.end());
    SmallVector<PreparedUnit *> pending(featureEventInputs.begin(),
                                        featureEventInputs.end());
    llvm::DenseMap<PreparedUnit *, SmallVector<PreparedUnit *, 2>> dependents;
    llvm::DenseMap<PreparedUnit *, unsigned> dependencyCounts;
    llvm::DenseSet<std::pair<PreparedUnit *, PreparedUnit *>> edges;
    auto addDependency = [&](PreparedUnit *producer, PreparedUnit *consumer) {
      if (!edges.insert({producer, consumer}).second)
        return;
      dependents[producer].push_back(consumer);
      ++dependencyCounts[consumer];
    };
    for (size_t cursor = 0; cursor != pending.size(); ++cursor) {
      PreparedUnit *consumer = pending[cursor];
      if (computedEventSet.contains(consumer)) {
        std::string destination =
            canonicalPath(cast<semantic::SVPortConnectionOp>(consumer->source)
                              .getInternalPath()
                              .value_or(StringRef{}));
        for (const auto &written : unitWrittenCaptures[consumer->source])
          if (canonicalPath(written.getKey()) != destination) {
            emitError(getSemanticLocation(consumer->source))
                << "computed event input startup expression has effects "
                   "outside its formal";
            return abort();
          }
      }
      auto addReadDependencies = [&](StringRef path) -> LogicalResult {
        auto found = producersByPath.find(canonicalPath(path));
        if (found == producersByPath.end())
          return success();
        for (PreparedUnit *producer : found->second) {
          if (producer == consumer) {
            emitError(getSemanticLocation(consumer->source))
                << "computed event input startup dependency is cyclic";
            return failure();
          }
          if (allEventInputs.contains(producer) &&
              !featureEventInputs.contains(producer))
            continue;
          addDependency(producer, consumer);
          if (startupSet.insert(producer).second)
            pending.push_back(producer);
        }
        return success();
      };
      for (const auto &read : unitReadCaptures[consumer->source])
        if (failed(addReadDependencies(read.getKey())))
          return abort();
      // An output port's internal source is implicit in its semantic
      // connection rather than represented by an expression region, so the
      // capture inventory only contains the external destination. Follow the
      // internal source explicitly when it lies in a computed-event startup
      // closure.
      if (auto connection =
              dyn_cast<semantic::SVPortConnectionOp>(consumer->source);
          connection &&
          connection.getDirection() == semantic::SVArgumentDirection::Out)
        if (failed(addReadDependencies(
                connection.getInternalPath().value_or(StringRef{}))))
          return abort();
    }

    for (auto &entry : dependents)
      llvm::sort(entry.second, [&](PreparedUnit *lhs, PreparedUnit *rhs) {
        return unitOrder.lookup(lhs) < unitOrder.lookup(rhs);
      });
    std::map<unsigned, PreparedUnit *> ready;
    for (PreparedUnit &unit : units)
      if (startupSet.contains(&unit) && dependencyCounts.lookup(&unit) == 0)
        ready.emplace(unitOrder.lookup(&unit), &unit);
    SmallVector<PreparedUnit *> startupOrder;
    while (!ready.empty()) {
      auto next = ready.begin();
      PreparedUnit *producer = next->second;
      ready.erase(next);
      startupOrder.push_back(producer);
      for (PreparedUnit *consumer : dependents[producer])
        if (--dependencyCounts[consumer] == 0)
          ready.emplace(unitOrder.lookup(consumer), consumer);
    }
    if (startupOrder.size() != startupSet.size()) {
      emitError(getSemanticLocation(computedEventInputs.front()->source))
          << "computed event input startup dependency is cyclic";
      return abort();
    }

    llvm::StringSet<> featureOutputs;
    for (PreparedUnit *unit : featureEventInputs) {
      auto connection = cast<semantic::SVPortConnectionOp>(unit->source);
      featureOutputs.insert(
          canonicalPath(connection.getInternalPath().value_or(StringRef{})));
    }
    struct WatchedPaths {
      SmallVector<std::string> all;
      SmallVector<std::string> signalTriggers;
      bool unresolvedEventCall = false;
    };
    auto leadingWatchedPaths = [&](const PreparedUnit &unit) {
      WatchedPaths result;
      auto procedure =
          dyn_cast<semantic::SVProceduralBlockSymbolOp>(unit.source);
      auto collectExpression = [&](Operation *expression, bool signalTrigger) {
        expression->walk([&](Operation *nested) {
          if (auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path")) {
            result.all.push_back(referenced.getValue().str());
            if (signalTrigger)
              result.signalTriggers.push_back(referenced.getValue().str());
          }
          auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
          if (!call)
            return;
          Operation *target = resolveDirectCallee(call);
          SmallVector<const PreparedVirtualInterfaceCallee *> virtualTargets =
              preparedUnits.resolveVirtualInterfaceCallees(call);
          FailureOr<Type> callType = getNormalizedSemanticType(call);
          if (!target && virtualTargets.empty()) {
            result.unresolvedEventCall |=
                succeeded(callType) && isa<sim::EventType>(*callType);
            return;
          }
          auto collectReads = [&](Operation *callee) {
            for (const auto &read : unitReadCaptures[callee]) {
              result.all.push_back(read.getKey().str());
              if (signalTrigger)
                result.signalTriggers.push_back(read.getKey().str());
            }
          };
          collectReads(target);
          for (const PreparedVirtualInterfaceCallee *candidate : virtualTargets)
            collectReads(candidate->source);
        });
      };
      auto collectEvent = [&](semantic::SVSignalEventControlOp event) {
        SmallVector<Operation *> children = getChildren(event);
        if (children.empty())
          return;
        FailureOr<Type> type = getNormalizedSemanticType(children.front());
        if (failed(type)) {
          result.unresolvedEventCall = true;
          return;
        }
        collectExpression(children.front(), !isa<sim::EventType>(*type));
      };
      if (!procedure) {
        // Clocking-event and sequence-endpoint monitors have no procedural
        // wrapper. Classify each watched primary exactly as an ordinary event
        // list does; an iff guard is a condition, not a trigger that must arm
        // ahead of its time-zero producer.
        unit.source->walk([&](semantic::SVSignalEventControlOp event) {
          collectEvent(event);
        });
        return result;
      }
      SmallVector<Operation *> body = getChildren(procedure);
      Operation *leading = body.empty() ? nullptr : leadingStatement(body[0]);
      auto timed = dyn_cast_or_null<semantic::SVTimedStatementOp>(leading);
      SmallVector<Operation *> timedChildren =
          timed ? getChildren(timed) : SmallVector<Operation *>{};
      if (timedChildren.empty())
        return result;
      Operation *control = timedChildren.front();
      if (auto event = dyn_cast<semantic::SVSignalEventControlOp>(control))
        collectEvent(event);
      else if (auto list = dyn_cast<semantic::SVEventListControlOp>(control))
        for (Operation *member : getChildren(list))
          if (auto event = dyn_cast<semantic::SVSignalEventControlOp>(member))
            collectEvent(event);
      return result;
    };

    llvm::SmallPtrSet<PreparedUnit *, 16> affectedWaits;
    for (PreparedUnit &unit : units) {
      if (!isRootSpawned(unit) || !startsByWaiting(unit))
        continue;
      WatchedPaths watched = leadingWatchedPaths(unit);
      bool affected = llvm::any_of(watched.all, [&](const std::string &path) {
        return featureOutputs.contains(canonicalPath(path));
      });
      if (!affected)
        continue;
      if (watched.unresolvedEventCall) {
        emitError(getSemanticLocation(unit.source))
            << "computed event input startup ordering cannot resolve this "
               "event-control call";
        return abort();
      }
      bool observesPrerequisite =
          llvm::any_of(watched.signalTriggers, [&](const std::string &path) {
            auto found = producersByPath.find(canonicalPath(path));
            return found != producersByPath.end() &&
                   llvm::any_of(found->second, [&](PreparedUnit *producer) {
                     return startupSet.contains(producer) &&
                            !featureEventInputs.contains(producer);
                   });
          });
      if (observesPrerequisite) {
        emitError(getSemanticLocation(unit.source))
            << "computed event input startup dependency is cyclic through "
               "this event control";
        return abort();
      }
      affectedWaits.insert(&unit);
    }

    for (PreparedUnit *unit : earlyEventInputs)
      if (!featureEventInputs.contains(unit))
        if (failed(spawnRootUnit(*unit)))
          return abort();
    for (PreparedUnit &unit : units)
      if (isRootSpawned(unit) && startsByWaiting(unit) &&
          !affectedWaits.contains(&unit))
        if (failed(spawnRootUnit(unit)))
          return abort();
    for (PreparedUnit *unit : startupOrder) {
      ::talos::schedule::set<sim::computedEventStartupAttrName>(
          unit->function, UnitAttr::get(context));
      if (failed(spawnRootUnit(*unit)))
        return abort();
      featureSpawned.insert(unit);
    }
    for (PreparedUnit &unit : units)
      if (affectedWaits.contains(&unit))
        if (failed(spawnRootUnit(unit)))
          return abort();
  }

  // Then propagate the continuous drivers, so a constant reaches its readers
  // instead of racing them in source order. Re-evaluation stays event-driven,
  // so this only fixes which side of the time-zero race a constant lands on.
  for (PreparedUnit &unit : units)
    if (isRootSpawned(unit) && !initializesEventInput(unit) &&
        !featureSpawned.contains(&unit) && !startsByWaiting(unit) &&
        propagatesConstantsAtTimeZero(unit))
      if (failed(spawnRootUnit(unit)))
        return abort();

  // IEEE 1800-2017 9.2.2.2 requires the automatic time-zero activation of an
  // always_comb procedure to occur after all initial and always procedures
  // have started. Section 9.2.2.3 applies the same rule to always_latch.
  for (PreparedUnit &unit : units) {
    if (!isRootSpawned(unit) || startsByWaiting(unit) ||
        propagatesConstantsAtTimeZero(unit) ||
        hasDeferredTimeZeroActivation(unit))
      continue;
    if (failed(spawnRootUnit(unit)))
      return abort();
  }
  for (PreparedUnit &unit : units)
    if (isRootSpawned(unit) && hasDeferredTimeZeroActivation(unit))
      if (failed(spawnRootUnit(unit)))
        return abort();
  // Make virtual dispatch edges visible to generic symbol reachability while
  // the prepared semantic calls still retain their static method identity.
  // A live virtual call keeps every effective implementation compatible with
  // its receiver type; a dead caller contributes no roots. The early
  // devirtualization pass compacts the surviving slots after symbol DCE.
  {
    analysis::ClassDispatchAnalysis dispatch(design);
    llvm::StringMap<sim::SimClassMethodDeclOp> methods;
    design.walk([&](sim::SimClassMethodDeclOp method) {
      methods[method.getSymName()] = method;
    });
    llvm::StringMap<SmallVector<Attribute>> targetsByMethod;
    llvm::DenseMap<Operation *, llvm::SetVector<Attribute>> targetsByFunction;
    llvm::DenseSet<std::pair<Operation *, Operation *>>
        retainedDispatchFamilies;
    // Covergroup templates remain in the semantic root until LowerUnit
    // materializes sample helpers. Their virtual/interface calls are outside
    // the design body but require the same compatible implementation roots.
    module.walk([&](semantic::SVCallExpressionOp call) {
      if (!sim::has<sim::metadata::ClassVirtual>(call))
        return;
      auto reference = sim::get<sim::metadata::ClassMethod>(call);
      auto slot = sim::get<sim::metadata::ClassSlot>(call);
      auto signature = sim::get<sim::metadata::ClassSignature>(call);
      auto found =
          reference ? methods.find(reference.getValue()) : methods.end();
      if (found == methods.end() || !slot || !signature)
        return;
      sim::SimClassMethodDeclOp method = found->second;
      auto [cached, inserted] =
          targetsByMethod.try_emplace(method.getSymName());
      if (inserted) {
        sim::SimClassDeclOp owner = dispatch.lookup(method.getOwner());
        for (sim::SimClassMethodDeclOp target :
             dispatch.compatibleImplementations(
                 owner, slot.getValue().getZExtValue(),
                 signature.getValue().getZExtValue(), method.getIsTask()))
          cached->second.push_back(
              FlatSymbolRefAttr::get(context, target.getSymName()));
      }
      if (sim::SimFuncOp function = call->getParentOfType<sim::SimFuncOp>();
          function &&
          retainedDispatchFamilies.insert({function, method}).second)
        targetsByFunction[function].insert(cached->second.begin(),
                                           cached->second.end());
      if (call->getParentOfType<semantic::SVCovergroupTypeOp>() &&
          retainedDispatchFamilies.insert({nullptr, method}).second)
        retainedCoverageSymbols.insert(cached->second.begin(),
                                       cached->second.end());
    });
    for (auto &[operation, targetSet] : targetsByFunction) {
      sim::SimFuncOp function = cast<sim::SimFuncOp>(operation);
      OpBuilder markerBuilder =
          OpBuilder::atBlockBegin(&function.getBody().front());
      sim::SimClassDispatchTargetsOp::create(
          markerBuilder, function.getLoc(),
          builder.getArrayAttr(targetSet.getArrayRef()));
    }
  }

  if (!retainedCoverageSymbols.empty())
    cov::set<cov::RetainedSymbols>(
        rootInitializer,
        builder.getArrayAttr(retainedCoverageSymbols.getArrayRef()));
  sim::SimReturnOp::create(rootBuilder, module.getLoc(), ValueRange{});
}

void TalosSimPreparePass::runOnOperation() {
  TalosSimPreparePassOptions options;
  options.optimizeInputNets = optimizeInputNets;
  options.pruneUnusedCoverage = pruneUnusedCoverage;
  options.preserveVPIMethodBindings = preserveVPIMethodBindings;
  options.preserveVPIBoxBindings = preserveVPIBoxBindings;
  options.enableVPITimingWrites = enableVPITimingWrites;
  options.preserveVPIFrames = preserveVPIFrames;
  DesignPreparation preparation(getOperation(), options);
  preparation.run();
  if (preparation.hasFailed())
    signalPassFailure();
}

} // namespace
} // namespace talos
