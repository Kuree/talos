//===- CoverageCovergroups.cpp - Covergroups ------------------------------===//
//
// Covergroup construction, options, sampling and formal arguments, and their
// C entry points.
//
//===----------------------------------------------------------------------===//

#include "CoverageShared.h"

using namespace talos::runtime::coverage;

namespace {

const talos::coverage::FunctionalContainerType *
functionalContainerType(const CoverageState &coverage, uint64_t valueType) {
  if (!valueType || !coverage.constructionSchemas)
    return nullptr;
  auto found = coverage.constructionSchemas->containerTypes.find(valueType);
  return found == coverage.constructionSchemas->containerTypes.end()
             ? nullptr
             : &found->second;
}

const talos::coverage::FunctionalContainerType *
functionalDefaultContainerType(const CoverageState &coverage,
                               uint64_t formalID) {
  if (!coverage.constructionSchemas)
    return nullptr;
  auto found = coverage.constructionSchemas->formalValueTypes.find(formalID);
  return found == coverage.constructionSchemas->formalValueTypes.end()
             ? nullptr
             : functionalContainerType(coverage, found->second);
}

const talos::coverage::FunctionalAggregateType *
functionalAggregateType(const CoverageState &coverage, uint64_t id) {
  if (!coverage.constructionSchemas)
    return nullptr;
  auto found = coverage.constructionSchemas->aggregateTypes.find(id);
  return found == coverage.constructionSchemas->aggregateTypes.end()
             ? nullptr
             : &found->second;
}

const talos::coverage::FunctionalAggregateType *
functionalDefaultAggregateType(const CoverageState &coverage, uint64_t formal) {
  if (!coverage.constructionSchemas)
    return nullptr;
  auto found = coverage.constructionSchemas->formalValueTypes.find(formal);
  return found == coverage.constructionSchemas->formalValueTypes.end()
             ? nullptr
             : functionalAggregateType(coverage, found->second);
}

const talos::coverage::FunctionalClassType *
functionalClassType(const CoverageState &coverage, uint64_t id) {
  if (!coverage.constructionSchemas)
    return nullptr;
  auto found = coverage.constructionSchemas->classTypes.find(id);
  return found == coverage.constructionSchemas->classTypes.end()
             ? nullptr
             : &found->second;
}

const talos::coverage::FunctionalClassType *
functionalDefaultClassType(const CoverageState &coverage, uint64_t formal) {
  if (!coverage.constructionSchemas)
    return nullptr;
  auto found = coverage.constructionSchemas->formalValueTypes.find(formal);
  return found == coverage.constructionSchemas->formalValueTypes.end()
             ? nullptr
             : functionalClassType(coverage, found->second);
}

bool validateClassFormal(talos_rt_context *context, talos_rt_object_v1 *object,
                         const talos::coverage::FunctionalClassType *type) {
  if (!type)
    return false;
  const auto *descriptor =
      talos_rt_managed_class_lookup(context, type->classType);
  return descriptor &&
         (!object ||
          (talos_rt_managed_object_belongs_to(context, object) &&
           talos_rt_managed_object_kind(object) == TALOS_RT_MANAGED_CLASS &&
           talos_rt_v1_object_is_instance(object, descriptor)));
}

uint64_t formalValueType(const CoverageState &coverage, uint64_t formal) {
  if (!coverage.constructionSchemas)
    return 0;
  auto found = coverage.constructionSchemas->formalValueTypes.find(formal);
  return found == coverage.constructionSchemas->formalValueTypes.end()
             ? 0
             : found->second;
}

bool validateProcessFormal(talos_rt_context *context, uint64_t handle) {
  if (!handle)
    return true;
  talos_rt_process_state state = TALOS_RT_PROCESS_FINISHED;
  return talos_rt_v1_process_status(context, handle, &state) == TALOS_RT_OK;
}

bool validateSemaphoreFormal(talos_rt_context *context,
                             talos_rt_object_v1 *object) {
  if (!object)
    return true;
  if (!talos_rt_managed_object_belongs_to(context, object))
    return false;
  // A zero-key readiness query checks the private bucket descriptor without
  // acquiring keys or disturbing queued waiters.
  bool ready = false;
  return talos_rt_semaphore_keys_ready(object, 0, ready) == TALOS_RT_OK;
}

bool validateVirtualInterfaceFormal(talos_rt_context *context, uint64_t handle,
                                    uint64_t valueType) {
  if (!handle)
    return true;
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->constructionSchemas)
    return false;
  const auto &schemas = *coverage->constructionSchemas;
  auto type = schemas.virtualInterfaceTypes.find(valueType);
  auto scope = schemas.virtualInterfaceScopes.find(handle);
  return type != schemas.virtualInterfaceTypes.end() &&
         scope != schemas.virtualInterfaceScopes.end() &&
         type->second == scope->second;
}

bool validateCovergroupFormal(talos_rt_context *context, uint64_t handle,
                              uint64_t type) {
  CoverageState *coverage = coverageState(context, false);
  if (!coverage || !coverage->constructionSchemas ||
      !coverage->constructionSchemas->hierarchy.contains(type))
    return false;
  if (!handle)
    return true;
  auto found = coverage->instances.find(handle);
  return found != coverage->instances.end() &&
         coverage->constructionSchemas->hierarchy.isInstanceOf(
             found->second.typeID, type);
}

bool validateAggregateFormal(
    talos_rt_context *context, talos_rt_object_v1 *object,
    const talos::coverage::FunctionalAggregateType *type) {
  if (!type || !object || !talos_rt_managed_object_belongs_to(context, object))
    return false;
  const talos_rt_element_type_v1 *element = nullptr;
  return talos_rt_reference_path_element(object, &element) == TALOS_RT_OK &&
         element->kind == TALOS_RT_ELEMENT_AGGREGATE &&
         element->type_id == type->elementType &&
         element->value_size == type->valueSize &&
         element->alignment == type->alignment && element->flags == type->flags;
}

bool validateContainerFormal(
    talos_rt_context *context, talos_rt_object_v1 *object,
    const talos::coverage::FunctionalContainerType *type) {
  if (!type)
    return false;
  if (!object)
    return true;
  if (!talos_rt_managed_object_belongs_to(context, object))
    return false;
  if (type->kind == talos::coverage::FunctionalContainerKind::Mailbox) {
    talos_rt_object_v1 *payload = nullptr;
    if (talos_rt_builtin_class_payload(object, BuiltinClassKind::Mailbox,
                                       &payload) != TALOS_RT_OK)
      return false;
    object = payload;
  }
  const auto *element =
      talos_rt_managed_element_type_lookup(context, type->elementType);
  if (!element)
    return false;
  struct Validation {
    const talos::coverage::FunctionalContainerType &type;
    const talos_rt_element_type_v1 *element;
  } validation{*type, element};
  return talos_rt_managed_object_access(
             object, TALOS_RT_MANAGED_CONTAINER,
             [](void *environment, uint8_t *data,
                uint64_t extent) -> talos_rt_status {
               if (extent != sizeof(talos::runtime_detail::ContainerHeader))
                 return TALOS_RT_INVALID_HANDLE;
               const auto &header = *reinterpret_cast<
                   const talos::runtime_detail::ContainerHeader *>(data);
               const auto &validation =
                   *static_cast<const Validation *>(environment);
               const auto &type = validation.type;
               bool mailbox = type.kind ==
                              talos::coverage::FunctionalContainerKind::Mailbox;
               uint32_t kind = mailbox ? TALOS_RT_CONTAINER_QUEUE
                                       : static_cast<uint32_t>(type.kind);
               return header.kind == kind &&
                              header.isMailbox ==
                                  static_cast<uint32_t>(mailbox) &&
                              header.element == validation.element &&
                              header.keyKind ==
                                  static_cast<uint32_t>(type.keyKind) &&
                              header.keyWidth == type.keyWidth &&
                              (mailbox || header.bound == type.bound)
                          ? TALOS_RT_OK
                          : TALOS_RT_INVALID_DESIGN;
             },
             &validation) == TALOS_RT_OK;
}

bool validateValue(
    talos_rt_context *context, const talos_rt_functional_value_v1 &value,
    talos::coverage::FunctionalExpressionResultKind result, uint64_t width,
    bool reference,
    const talos::coverage::FunctionalContainerType *containerType = nullptr,
    const talos::coverage::FunctionalAggregateType *aggregateType = nullptr,
    const talos::coverage::FunctionalClassType *classType = nullptr,
    uint64_t valueType = 0) {
  using Result = talos::coverage::FunctionalExpressionResultKind;
  if (talos::coverage::isRealResultKind(result))
    width = talos::coverage::getRealResultBitWidth(result);
  // Boolean schema descriptors have no integral type width, but their helper
  // ABI representation is the canonical one-bit logic value.
  if (result == Result::Boolean)
    width = 1;
  else if ((result == Result::String || result == Result::Container ||
            result == Result::ClassHandle || result == Result::Chandle ||
            result == Result::Event || result == Result::Covergroup ||
            result == Result::Process || result == Result::VirtualInterface ||
            result == Result::Semaphore || result == Result::Mailbox) &&
           reference)
    width = sizeof(talos_rt_string_v1) * 8;
  if (!value.id)
    return false;
  if (reference) {
    if (!(value.kind == TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF &&
          value.bit_width == width && value.value_size == (width + 7) / 8 &&
          !value.value && !value.unknown && value.argument_ref_kind <= 2 &&
          (value.argument_ref_kind == 0 || value.owner)))
      return false;
    if (result == Result::Aggregate)
      return aggregateType &&
             (value.argument_ref_kind != 2 ||
              validateAggregateFormal(context, value.owner, aggregateType));
    if (result != Result::Container && result != Result::ClassHandle &&
        result != Result::Covergroup && result != Result::Process &&
        result != Result::VirtualInterface && result != Result::Semaphore &&
        result != Result::Mailbox)
      return true;
    const uint8_t *stateValue =
        context->nativeStateValue
            ? context->nativeStateValue
            : reinterpret_cast<const uint8_t *>(context->stateValue.data());
    const uint8_t *stateUnknown =
        context->nativeStateValue
            ? context->nativeStateUnknown
            : reinterpret_cast<const uint8_t *>(context->stateUnknown.data());
    uint64_t stateBits = context->nativeStateValue
                             ? context->nativeStateBitCount
                             : context->stateValue.size() * uint64_t{64};
    uint64_t word = 0;
    if (talos_rt_v1_argument_ref_load(
            context, stateValue, stateUnknown, stateBits, value.owner,
            value.payload, value.argument_ref_kind, 64, 8, 0,
            result == Result::Covergroup || result == Result::Process ||
                    result == Result::VirtualInterface
                ? TALOS_RT_ARGUMENT_VALUE_BITS
                : TALOS_RT_ARGUMENT_VALUE_CLASS,
            &word, nullptr) != TALOS_RT_OK)
      return false;
    if (result == Result::Covergroup)
      return validateCovergroupFormal(context, word, valueType);
    if (result == Result::Process)
      return validateProcessFormal(context, word);
    if (result == Result::VirtualInterface)
      return validateVirtualInterfaceFormal(context, word, valueType);
    auto *object = talos_rt_object_from_managed_word(word);
    return talos_rt_managed_word_from_object(object) == word &&
           (result == Result::Semaphore
                ? validateSemaphoreFormal(context, object)
            : result == Result::ClassHandle
                ? validateClassFormal(context, object, classType)
                : validateContainerFormal(context, object, containerType));
  }
  if (result == Result::Covergroup || result == Result::Process ||
      result == Result::VirtualInterface)
    return value.kind == (result == Result::VirtualInterface
                              ? TALOS_RT_FUNCTIONAL_VALUE_VIRTUAL_INTERFACE
                          : result == Result::Process
                              ? TALOS_RT_FUNCTIONAL_VALUE_PROCESS
                              : TALOS_RT_FUNCTIONAL_VALUE_COVERGROUP) &&
           !value.bit_width && !value.value_size && !value.value &&
           !value.unknown && !value.owner && !value.argument_ref_kind &&
           (result == Result::VirtualInterface
                ? validateVirtualInterfaceFormal(context, value.payload,
                                                 valueType)
            : result == Result::Process
                ? validateProcessFormal(context, value.payload)
                : validateCovergroupFormal(context, value.payload, valueType));
  if (result == Result::Chandle || result == Result::Event)
    return value.kind == (result == Result::Event
                              ? TALOS_RT_FUNCTIONAL_VALUE_EVENT
                              : TALOS_RT_FUNCTIONAL_VALUE_CHANDLE) &&
           !value.bit_width && !value.value_size && !value.value &&
           !value.unknown && !value.owner && !value.argument_ref_kind;
  if (result == Result::Semaphore)
    return value.kind == TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE &&
           !value.bit_width && !value.value_size && !value.value &&
           !value.unknown && !value.payload && !value.argument_ref_kind &&
           validateSemaphoreFormal(context, value.owner);
  if (result == Result::ClassHandle)
    return value.kind == TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE &&
           !value.bit_width && !value.value_size && !value.value &&
           !value.unknown && !value.payload && !value.argument_ref_kind &&
           validateClassFormal(context, value.owner, classType);
  if (result == Result::Aggregate)
    return value.kind == TALOS_RT_FUNCTIONAL_VALUE_MANAGED_AGGREGATE &&
           !value.bit_width && !value.value_size && !value.value &&
           !value.unknown && !value.payload && !value.argument_ref_kind &&
           validateAggregateFormal(context, value.owner, aggregateType);
  if (result == Result::Container || result == Result::Mailbox)
    return value.kind == (result == Result::Mailbox
                              ? TALOS_RT_FUNCTIONAL_VALUE_MAILBOX
                              : TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER) &&
           !value.bit_width && !value.value_size && !value.value &&
           !value.unknown && !value.payload && !value.argument_ref_kind &&
           validateContainerFormal(context, value.owner, containerType);
  if (result == Result::String)
    return value.kind == TALOS_RT_FUNCTIONAL_VALUE_STRING &&
           value.bit_width == 0 && value.value_size == 0 && !value.value &&
           !value.unknown && !value.owner && value.argument_ref_kind == 0 &&
           talos_rt_validate_string(context, value.payload) == TALOS_RT_OK;
  if (result == Result::TupleQueue || result == Result::Set)
    return value.kind == TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER &&
           value.bit_width == 0 && value.value_size == 0 && !value.value &&
           !value.unknown && !value.payload && !value.argument_ref_kind &&
           (!value.owner ||
            (talos_rt_managed_object_belongs_to(context, value.owner) &&
             talos_rt_managed_object_kind(value.owner) ==
                 TALOS_RT_MANAGED_CONTAINER));
  if (value.owner || value.payload || value.argument_ref_kind || !value.value)
    return false;
  if (talos::coverage::isRealResultKind(result))
    return value.kind == (result == Result::ShortReal
                              ? TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL
                              : TALOS_RT_FUNCTIONAL_VALUE_REAL) &&
           value.bit_width == width && value.value_size == width / 8 &&
           !value.unknown;
  if (result != Result::Boolean && result != Result::Integral)
    return false;
  if ((value.kind != TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL &&
       value.kind != TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) ||
      value.bit_width != width || !width ||
      value.value_size != (width + 7) / 8 ||
      (value.kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) !=
          (value.unknown != nullptr))
    return false;
  unsigned tail = width % 8;
  if (!tail)
    return true;
  uint8_t padding = static_cast<uint8_t>(~((uint16_t{1} << tail) - 1));
  auto *aval = static_cast<const uint8_t *>(value.value);
  auto *bval = static_cast<const uint8_t *>(value.unknown);
  return !(aval[value.value_size - 1] & padding) &&
         (!bval || !(bval[value.value_size - 1] & padding));
}

void snapshotValue(const talos_rt_functional_value_v1 &source,
                   FunctionalCoverageValue &destination) {
  destination.id = source.id;
  destination.bitWidth = source.bit_width;
  destination.valueSize = source.value_size;
  destination.kind = source.kind;
  destination.argumentRefKind = source.argument_ref_kind;
  destination.owner = source.owner;
  destination.payload = source.payload;
  if (source.kind == TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_MANAGED_AGGREGATE ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_MAILBOX ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_CHANDLE ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_EVENT ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_COVERGROUP ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_PROCESS ||
      source.kind == TALOS_RT_FUNCTIONAL_VALUE_VIRTUAL_INTERFACE)
    return;
  // Strings are immutable values. The context's service-root enumerator
  // retains this captured managed word independently of the caller's storage.
  if (source.kind == TALOS_RT_FUNCTIONAL_VALUE_STRING)
    return;
  auto *value = static_cast<const uint8_t *>(source.value);
  destination.value.assign(value, value + source.value_size);
  if (source.unknown) {
    auto *unknown = static_cast<const uint8_t *>(source.unknown);
    destination.unknown.assign(unknown, unknown + source.value_size);
  }
}

FunctionalCoverageDiagnosticIndex &
indexFunctionalDiagnostics(CoverageState &coverage) {
  if (!coverage.diagnosticIndex)
    coverage.diagnosticIndex =
        std::make_shared<FunctionalCoverageDiagnosticIndex>();
  auto &index = *coverage.diagnosticIndex;
  const auto &rows = index.rows;
  for (; index.indexed != rows.size(); ++index.indexed) {
    const auto &row = rows[index.indexed];
    index.positions.emplace(
        std::make_tuple(row.run, row.bin, row.instance, row.simulationTime),
        index.indexed);
  }
  return index;
}

uint64_t readPlaneLimb(const void *plane, uint64_t size, uint32_t ordinal) {
  return readLittleEndianLimb(plane, size, ordinal);
}

} // namespace

bool coverage::functionalBooleanTrue(
    const talos_rt_functional_value_v1 &value) {
  uint64_t unknown = readPlaneLimb(value.unknown, value.value_size, 0);
  uint64_t encoded = readPlaneLimb(value.value, value.value_size, 0);
  // !simulation.logic transports (aval ^ bval, bval).  IEEE boolean
  // conversion accepts only a known one; X and Z are not true.
  uint64_t aval = value.kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                      ? encoded ^ unknown
                      : encoded;
  return !(unknown & 1) && (aval & 1);
}

namespace {

int compareIntegral(
    const talos_rt_functional_value_v1 &value,
    const std::vector<talos::coverage::ResolvedFunctionalValueLimb> &limbs,
    const talos::coverage::ResolvedFunctionalValueAtom &atom, bool high,
    talos::coverage::CoverageSignedness signedness) {
  uint32_t count = static_cast<uint32_t>((value.bit_width + 63) / 64);
  for (uint32_t reverse = count; reverse != 0; --reverse) {
    uint32_t ordinal = reverse - 1;
    uint64_t actual = readPlaneLimb(value.value, value.value_size, ordinal);
    uint64_t bound = 0;
    if (ordinal < atom.limbCount) {
      const auto &limb = limbs[atom.firstLimb + ordinal];
      bound = high ? limb.highAval : limb.lowAval;
    }
    if (ordinal == count - 1 &&
        signedness == talos::coverage::CoverageSignedness::Signed) {
      uint64_t sign = uint64_t{1} << ((value.bit_width - 1) % 64);
      actual ^= sign;
      bound ^= sign;
    }
    if (actual != bound)
      return actual < bound ? -1 : 1;
  }
  return 0;
}

bool valueSetMatches(const talos::coverage::Database &schema,
                     const talos::coverage::ResolvedFunctionalValueSet *set,
                     const talos_rt_functional_value_v1 &value) {
  if (!set || (set->kind == talos::coverage::FunctionalValueSetKind::Integral &&
               set->bitWidth != value.bit_width))
    return false;
  for (uint32_t atomIndex = 0; atomIndex != set->atomCount; ++atomIndex) {
    const auto &atom =
        schema.resolvedFunctionalValueAtoms[set->firstAtom + atomIndex];
    if (atom.kind == talos::coverage::FunctionalValueAtomKind::RealInterval) {
      auto real = functionalRealValue(value);
      if (!real)
        continue;
      double actual = *real, low = 0.0, high = 0.0;
      std::memcpy(&low, &atom.realLowBits, sizeof(low));
      std::memcpy(&high, &atom.realHighBits, sizeof(high));
      bool lower =
          (atom.flags & talos::coverage::FunctionalValueAtomLowerUnbounded) ||
          ((atom.flags & talos::coverage::FunctionalValueAtomLowerInclusive)
               ? actual >= low
               : actual > low);
      bool upper =
          (atom.flags & talos::coverage::FunctionalValueAtomUpperUnbounded) ||
          ((atom.flags & talos::coverage::FunctionalValueAtomUpperInclusive)
               ? actual <= high
               : actual < high);
      if (lower && upper)
        return true;
      continue;
    }
    if (isFunctionalRealValueKind(value.kind))
      continue;
    bool exact = true;
    for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
      const auto &limb =
          schema.resolvedFunctionalValueLimbs[atom.firstLimb + limbIndex];
      uint64_t encoded =
          readPlaneLimb(value.value, value.value_size, limbIndex);
      uint64_t bval = readPlaneLimb(value.unknown, value.value_size, limbIndex);
      uint64_t aval = value.kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                          ? encoded ^ bval
                          : encoded;
      uint64_t mask = ~limb.wildcardMask;
      // A wildcard bin expands schema X/Z/? positions to 0 and 1 only.  A
      // sampled X or Z in such a position is never part of that expansion.
      exact &= !(bval & limb.wildcardMask) && !((aval ^ limb.lowAval) & mask) &&
               !((bval ^ limb.lowBval) & mask);
    }
    if (atom.kind == talos::coverage::FunctionalValueAtomKind::IntegralValue &&
        exact)
      return true;
    bool known = true;
    for (uint32_t limbIndex = 0; limbIndex != (value.bit_width + 63) / 64;
         ++limbIndex)
      known &= !readPlaneLimb(value.unknown, value.value_size, limbIndex);
    if (atom.kind == talos::coverage::FunctionalValueAtomKind::IntegralRange &&
        known) {
      int low = compareIntegral(value, schema.resolvedFunctionalValueLimbs,
                                atom, false, set->signedness);
      int high = compareIntegral(value, schema.resolvedFunctionalValueLimbs,
                                 atom, true, set->signedness);
      bool lower =
          (atom.flags & talos::coverage::FunctionalValueAtomLowerInclusive)
              ? low >= 0
              : low > 0;
      bool upper =
          (atom.flags & talos::coverage::FunctionalValueAtomUpperInclusive)
              ? high <= 0
              : high < 0;
      if (lower && upper)
        return true;
    }
  }
  return false;
}

} // namespace

struct FunctionalCoveragePreparedConstruction {
  uint32_t stamp = 0;
  std::unique_ptr<PreparedFunctionalConstruction> state;
};

talos_rt_status talos_rt_coverage_prepare_construction(
    talos_rt_context *context, uint64_t typeID,
    const talos_rt_functional_value_v1 *expressions, uint64_t expressionCount,
    uint64_t *outToken) {
  using namespace talos::coverage;
  if (!context || !typeID || !outToken || (expressionCount && !expressions))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, true);
    if (!coverage->schema)
      return TALOS_RT_INVALID_DESIGN;
    auto status = ensureFunctionalConstructionSchemas(*coverage);
    if (status != TALOS_RT_OK)
      return status;
    auto construction = coverage->constructionSchemas->types.find(typeID);
    if (construction == coverage->constructionSchemas->types.end())
      return TALOS_RT_INVALID_DESIGN;
    const auto &schema = *construction->second;
    size_t supplied = 0;
    for (const auto *expression :
         schemaOrdered(schema.functionalExpressions, typeID, true)) {
      if (expression->role == FunctionalExpressionRole::SelectorWith &&
          expression->resultKind == FunctionalExpressionResultKind::TupleQueue)
        continue;
      if (expression->role == FunctionalExpressionRole::FormalDefault &&
          (supplied == expressionCount ||
           expressions[supplied].id != expression->id))
        continue;
      if (supplied == expressionCount ||
          expressions[supplied].id != expression->id ||
          !validateValue(
              context, expressions[supplied], expression->resultKind,
              expression->resultKind == FunctionalExpressionResultKind::Real
                  ? 64
                  : expression->bitWidth,
              false,
              functionalDefaultContainerType(*coverage, expression->owner),
              functionalDefaultAggregateType(*coverage, expression->owner),
              functionalDefaultClassType(*coverage, expression->owner),
              formalValueType(*coverage, expression->owner)))
        return TALOS_RT_INVALID_DESIGN;
      ++supplied;
    }
    if (supplied != expressionCount)
      return TALOS_RT_INVALID_DESIGN;
    auto prepared = std::make_shared<FunctionalCoveragePreparedConstruction>();
    prepared->state = std::make_unique<PreparedFunctionalConstruction>();
    Database pending;
    Digest unused{};
    status = resolveStaticFunctionalType(
        context, pending, typeID, expressions, expressionCount, unused,
        *coverage->constructionSchemas, prepared->state.get(), &schema);
    if (status != TALOS_RT_OK)
      return status;
    uint64_t stamp =
        nextCoveragePreparationStamp.load(std::memory_order_relaxed);
    while (stamp <= UINT32_MAX &&
           !nextCoveragePreparationStamp.compare_exchange_weak(
               stamp, stamp + 1, std::memory_order_relaxed)) {
    }
    if (stamp > UINT32_MAX)
      return TALOS_RT_OUT_OF_RESOURCES;
    prepared->stamp = stamp;
    uint32_t slot = 0;
    if (!coverage->freePreparations.empty()) {
      slot = coverage->freePreparations.back();
      coverage->preparations[slot] = std::move(prepared);
      coverage->freePreparations.pop_back();
    } else {
      if (coverage->preparations.size() >= UINT32_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      slot = coverage->preparations.size();
      coverage->preparations.push_back(std::move(prepared));
    }
    *outToken = (stamp << 32) | (uint64_t{slot} + 1);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

talos_rt_status talos_rt_coverage_prepared_candidates(
    talos_rt_context *context, uint64_t token, uint64_t selector,
    uint32_t maximumCandidates, CoverageTupleQueueSnapshot &output) {
  if (!context || !token || !static_cast<uint32_t>(token) || !selector ||
      maximumCandidates > talos::coverage::MaxFunctionalCrossWithCandidates)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    uint32_t slot = static_cast<uint32_t>(token) - 1;
    if (!coverage || slot >= coverage->preparations.size() ||
        !coverage->preparations[slot] ||
        coverage->preparations[slot]->stamp != token >> 32)
      return TALOS_RT_INVALID_HANDLE;
    auto &prepared = *coverage->preparations[slot]->state;
    auto &queries = prepared.query();
    const auto &schema = prepared.database();
    const auto *root =
        queries.lookup(queries.selectors, schema.crossSelectorNodes, selector);
    const auto *plan = root ? queries.lookup(queries.crossPlans,
                                             schema.crossPlans, root->cross)
                            : nullptr;
    const auto *cross =
        root ? queries.lookup(queries.templateItems,
                              schema.resolvedFunctionalItems, root->cross)
             : nullptr;
    if (!root || !plan || !cross)
      return TALOS_RT_INVALID_DESIGN;
    std::vector<uint64_t> targets;
    for (uint32_t ordinal = 0; ordinal != plan->targetCount; ++ordinal)
      targets.push_back(
          schema.crossTargets[plan->firstTarget + ordinal].target);
    auto found = prepared.crosses.find(targets);
    if (found == prepared.crosses.end()) {
      auto index = std::make_shared<PreparedCrossValueIndex>(prepared);
      if (!index->build(*plan))
        return index->status;
      found =
          prepared.crosses.emplace(std::move(targets), std::move(index)).first;
    }
    return found->second->candidates(*plan, *root, cross->id, maximumCandidates,
                                     output);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

talos_rt_status talos_rt_coverage_release_preparation(talos_rt_context *context,
                                                      uint64_t token) {
  if (!context || !token || !static_cast<uint32_t>(token))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    uint32_t slot = static_cast<uint32_t>(token) - 1;
    if (!coverage || slot >= coverage->preparations.size() ||
        !coverage->preparations[slot] ||
        coverage->preparations[slot]->stamp != token >> 32)
      return TALOS_RT_INVALID_HANDLE;
    coverage->freePreparations.push_back(slot);
    coverage->preparations[slot].reset();
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status
talos_rt_v1_covergroup_prepare(talos_rt_context *context, uint64_t typeID,
                               const talos_rt_functional_value_v1 *expressions,
                               uint64_t expressionCount, uint64_t *outToken) {
  return talos_rt_coverage_prepare_construction(context, typeID, expressions,
                                                expressionCount, outToken);
}

extern "C" talos_rt_status
talos_rt_v1_covergroup_bind_with(talos_rt_context *context, uint64_t token,
                                 uint64_t selector, talos_rt_object_v1 *queue) {
  using namespace talos::coverage;
  if (!context || !token || !static_cast<uint32_t>(token) || !selector ||
      !queue)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    uint32_t slot = static_cast<uint32_t>(token) - 1;
    if (!coverage || slot >= coverage->preparations.size() ||
        !coverage->preparations[slot] ||
        coverage->preparations[slot]->stamp != token >> 32)
      return TALOS_RT_INVALID_HANDLE;
    auto &prepared = *coverage->preparations[slot]->state;
    auto &queries = prepared.query();
    const auto &schema = prepared.database();
    const auto *root =
        queries.lookup(queries.selectors, schema.crossSelectorNodes, selector);
    const auto *plan = root ? queries.lookup(queries.crossPlans,
                                             schema.crossPlans, root->cross)
                            : nullptr;
    const auto *cross =
        root ? queries.lookup(queries.templateItems,
                              schema.resolvedFunctionalItems, root->cross)
             : nullptr;
    if (!root || !plan || !cross || !root->withExpression)
      return TALOS_RT_INVALID_DESIGN;
    CoverageTupleQueueSnapshot snapshot;
    auto status = talos_rt_coverage_tuple_queue_snapshot(
        context, queue, plan->tupleElementType, plan->tupleProvenanceSpan,
        (plan->tupleFlags & CrossTupleFourState) != 0,
        MaxFunctionalCrossWithCandidates, snapshot);
    if (status != TALOS_RT_OK)
      return status;
    std::vector<uint64_t> targets;
    for (uint32_t ordinal = 0; ordinal != plan->targetCount; ++ordinal)
      targets.push_back(
          schema.crossTargets[plan->firstTarget + ordinal].target);
    auto found = prepared.crosses.find(targets);
    if (found == prepared.crosses.end()) {
      auto index = std::make_shared<PreparedCrossValueIndex>(prepared);
      if (!index->build(*plan))
        return index->status;
      found =
          prepared.crosses.emplace(std::move(targets), std::move(index)).first;
    }
    return found->second->bind(*plan, *root, cross->id, snapshot);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status
talos_rt_v1_covergroup_release_preparation(talos_rt_context *context,
                                           uint64_t token) {
  return talos_rt_coverage_release_preparation(context, token);
}

extern "C" talos_rt_status
talos_rt_v1_covergroup_candidates(talos_rt_context *context, uint64_t token,
                                  uint64_t selector, talos_rt_object_v1 *queue,
                                  uint32_t maximumCandidates) {
  if (!context || !token || !static_cast<uint32_t>(token) || !selector ||
      !queue ||
      maximumCandidates > talos::coverage::MaxFunctionalCrossWithCandidates)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    uint32_t slot = static_cast<uint32_t>(token) - 1;
    if (!coverage || slot >= coverage->preparations.size() ||
        !coverage->preparations[slot] ||
        coverage->preparations[slot]->stamp != token >> 32)
      return TALOS_RT_INVALID_HANDLE;
    auto &prepared = *coverage->preparations[slot]->state;
    auto &queries = prepared.query();
    const auto &schema = prepared.database();
    const auto *root =
        queries.lookup(queries.selectors, schema.crossSelectorNodes, selector);
    const auto *plan = root ? queries.lookup(queries.crossPlans,
                                             schema.crossPlans, root->cross)
                            : nullptr;
    if (!plan)
      return TALOS_RT_INVALID_DESIGN;
    CoverageTupleQueueSnapshot empty;
    talos_rt_status status = talos_rt_coverage_tuple_queue_snapshot(
        context, queue, plan->tupleElementType, plan->tupleProvenanceSpan,
        (plan->tupleFlags & talos::coverage::CrossTupleFourState) != 0, 0,
        empty);
    if (status != TALOS_RT_OK)
      return status;
    CoverageTupleQueueSnapshot values;
    status = talos_rt_coverage_prepared_candidates(context, token, selector,
                                                   maximumCandidates, values);
    if (status != TALOS_RT_OK)
      return status;
    ManagedExecutionScope execution(context);
    if (execution.getStatus() != TALOS_RT_OK)
      return execution.getStatus();
    talos_rt_gc_root_v1 rootGuard{};
    status = talos_rt_v1_gc_root_push(execution.getLane(), &rootGuard, &queue);
    if (status != TALOS_RT_OK)
      return status;
    for (uint64_t ordinal = 0; ordinal != values.count; ++ordinal) {
      status = talos_rt_v1_container_write_element(
          execution.getLane(), queue, static_cast<int64_t>(ordinal), nullptr,
          values.value.data() + ordinal * values.valueSize,
          values.fourState ? values.unknown.data() + ordinal * values.valueSize
                           : nullptr,
          0, 0);
      if (status != TALOS_RT_OK)
        break;
    }
    talos_rt_status pop =
        talos_rt_v1_gc_root_pop(execution.getLane(), &rootGuard);
    return status == TALOS_RT_OK ? pop : status;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

static talos_rt_status applyCovergroupCreate(
    talos_rt_context *context, uint64_t typeID,
    const talos_rt_functional_value_v1 *formals, uint64_t formalCount,
    const talos_rt_functional_value_v1 *expressions, uint64_t expressionCount,
    talos_rt_covergroup_v1 *outHandle) {
  if (!context || !typeID || !outHandle || (formalCount && !formals) ||
      (expressionCount && !expressions))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, true);
    if (!coverage->schema)
      return TALOS_RT_INVALID_DESIGN;
    talos_rt_status templateStatus =
        ensureFunctionalConstructionSchemas(*coverage);
    if (templateStatus != TALOS_RT_OK)
      return templateStatus;
    auto construction = coverage->constructionSchemas->types.find(typeID);
    if (construction == coverage->constructionSchemas->types.end())
      return TALOS_RT_INVALID_DESIGN;
    const auto &templateSchema = *construction->second;
    auto expectedFormals =
        schemaOrdered(templateSchema.functionalFormals, typeID, true);
    auto expectedExpressions =
        schemaOrdered(templateSchema.functionalExpressions, typeID, true);
    if (formalCount != expectedFormals.size())
      return TALOS_RT_INVALID_DESIGN;
    for (size_t index = 0; index != expectedFormals.size(); ++index) {
      const auto &formal = *expectedFormals[index];
      bool reference =
          formal.direction == talos::coverage::FunctionalFormalDirection::Ref;
      if (formals[index].id != formal.id ||
          !validateValue(
              context, formals[index], formal.resultKind,
              formal.resultKind ==
                      talos::coverage::FunctionalExpressionResultKind::Real
                  ? 64
                  : formal.bitWidth,
              reference, functionalContainerType(*coverage, formal.valueType),
              functionalAggregateType(*coverage, formal.valueType),
              functionalClassType(*coverage, formal.valueType),
              formal.valueType))
        return TALOS_RT_INVALID_DESIGN;
      if (reference && formals[index].argument_ref_kind != 0) {
        if (talos_rt_managed_object_context(formals[index].owner) != context)
          return TALOS_RT_INVALID_HANDLE;
        talos_rt_managed_kind_v1 expectedKind =
            formals[index].argument_ref_kind == 2
                ? TALOS_RT_MANAGED_REFERENCE_PATH
                : TALOS_RT_MANAGED_CLASS;
        if (talos_rt_managed_object_kind(formals[index].owner) != expectedKind)
          return TALOS_RT_INVALID_HANDLE;
      }
    }
    size_t supplied = 0;
    for (const auto *expression : expectedExpressions) {
      bool isDefault = expression->role ==
                       talos::coverage::FunctionalExpressionRole::FormalDefault;
      if (isDefault && (supplied == expressionCount ||
                        expressions[supplied].id != expression->id))
        continue;
      if (supplied == expressionCount ||
          expressions[supplied].id != expression->id ||
          !validateValue(
              context, expressions[supplied], expression->resultKind,
              expression->resultKind ==
                      talos::coverage::FunctionalExpressionResultKind::Real
                  ? 64
                  : expression->bitWidth,
              false,
              functionalDefaultContainerType(*coverage, expression->owner),
              functionalDefaultAggregateType(*coverage, expression->owner),
              functionalDefaultClassType(*coverage, expression->owner),
              formalValueType(*coverage, expression->owner)))
        return TALOS_RT_INVALID_DESIGN;
      ++supplied;
    }
    if (supplied != expressionCount)
      return TALOS_RT_INVALID_DESIGN;
    FunctionalCoverageTypeState *type = nullptr;
    talos_rt_status status = bindFunctionalType(
        context, *coverage, typeID, type, expressions, expressionCount);
    if (status != TALOS_RT_OK)
      return status;
    const auto &schema = type->configurationSchema ? *type->configurationSchema
                                                   : *coverage->schema;
    uint64_t handle = coverage->nextInstance;
    if (!handle)
      return TALOS_RT_OUT_OF_RESOURCES;
    FunctionalCoverageInstanceState instance;
    instance.typeID = typeID;
    instance.configuration = type->configuration;
    instance.strobe = type->strobe;
    if (talos_rt_runs_postponed(context) && context->readFrame)
      context->readFrame->made().groups.insert(handle);
    instance.instanceGoal = type->instanceGoal;
    instance.instanceWeight = type->instanceWeight;
    instance.itemGoals = type->itemGoals;
    instance.itemWeights = type->itemWeights;
    instance.itemAtLeast = type->itemAtLeast;
    instance.bins = type->bins;
    instance.transitionActive.resize(type->queryMetadata->transitionSlotCount);
    for (const FunctionalCoverageCrossState &cross : type->crosses)
      instance.crossAtLeast.emplace(cross.id, cross.atLeast);
    for (const auto &option : schema.functionalConfigurationOptions) {
      using Owner = talos::coverage::FunctionalConfigurationOptionOwnerKind;
      using Option = talos::coverage::FunctionalConfigurationOptionKind;
      using Scope = talos::coverage::FunctionalOptionScopeKind;
      if (option.type != typeID ||
          option.configuration != type->configuration ||
          option.scope != Scope::Instance)
        continue;
      if (option.ownerKind == Owner::Group && option.owner == typeID) {
        if (option.option == Option::AtLeast)
          instance.groupAtLeast = option.value;
        else if (option.option == Option::CrossNumPrintMissing)
          instance.groupCrossNumPrintMissing = option.value;
        else if (option.option == Option::Comment)
          instance.comments[0] = option.stringValue;
        continue;
      }
      if (option.ownerKind != Owner::Item)
        continue;
      const auto &metadata = *type->queryMetadata;
      auto position = metadata.itemPositions.find(option.owner);
      if (position == metadata.itemPositions.end())
        return TALOS_RT_INVALID_DESIGN;
      const auto *resolved = &metadata.items[position->second];
      if (option.option == Option::AtLeast)
        instance.explicitAtLeastItems.insert(resolved->templateItem);
      else if (option.option == Option::CrossNumPrintMissing) {
        if (resolved->kind != talos::coverage::FunctionalItemKind::Cross)
          return TALOS_RT_INVALID_DESIGN;
        instance.crossNumPrintMissing[resolved->templateItem] = option.value;
        instance.explicitCrossNumPrintMissingItems.insert(
            resolved->templateItem);
      } else if (option.option == Option::Comment)
        instance.comments[resolved->templateItem] = option.stringValue;
    }
    bool hasExplicitName = false;
    for (const auto &plan : schema.functionalOptionPlans) {
      if (plan.owner != typeID ||
          plan.ownerKind !=
              talos::coverage::FunctionalConfigurationOptionOwnerKind::Group ||
          plan.option !=
              talos::coverage::FunctionalConfigurationOptionKind::Name)
        continue;
      auto value = std::find_if(
          expressions, expressions + expressionCount,
          [&](const auto &entry) { return entry.id == plan.expression; });
      if (value == expressions + expressionCount ||
          value->kind != TALOS_RT_FUNCTIONAL_VALUE_STRING)
        return TALOS_RT_INVALID_DESIGN;
      status = copyManagedCoverageString(value->payload, instance.name);
      if (status != TALOS_RT_OK)
        return status;
      if (!talos::coverage::isValidUtf8(instance.name))
        return TALOS_RT_INVALID_DESIGN;
      hasExplicitName = true;
      break;
    }
    if (!hasExplicitName) {
      instance.name = "$auto$" + std::to_string(handle);
      instance.generatedName = true;
    }
    for (size_t index = 0; index != expectedFormals.size(); ++index) {
      FunctionalCoverageValue value;
      snapshotValue(formals[index], value);
      value.resultKind = expectedFormals[index]->resultKind;
      instance.formals.emplace(value.id, std::move(value));
    }
    if (type->instances.size() == type->instances.max_size())
      return TALOS_RT_OUT_OF_RESOURCES;
    if (type->instances.size() == type->instances.capacity())
      type->instances.reserve(
          std::max(type->instances.size() + 1,
                   std::min(type->instances.max_size(),
                            type->instances.capacity() * 2)));
    std::vector<uint64_t> retainedAutomaticRefs;
    retainedAutomaticRefs.reserve(instance.formals.size());
    auto insertion = coverage->instances.emplace(handle, std::move(instance));
    if (!insertion.second)
      return TALOS_RT_OUT_OF_RESOURCES;
    for (const auto &[id, formal] : insertion.first->second.formals) {
      (void)id;
      if (formal.kind != TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF ||
          formal.argumentRefKind != 0)
        continue;
      status = talos_rt_v1_native_state_retain(context, formal.payload);
      if (status != TALOS_RT_OK) {
        for (uint64_t payload : retainedAutomaticRefs)
          (void)talos_rt_v1_native_state_release(context, payload, 0);
        coverage->instances.erase(insertion.first);
        return status;
      }
      retainedAutomaticRefs.push_back(formal.payload);
    }
    // The reserve above makes this final publication non-throwing. From this
    // point onward the instance is reachable through both context indexes.
    type->instances.push_back(handle);
    ++coverage->nextInstance;
    *outHandle = handle;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_covergroup_create(
    talos_rt_context *context, uint64_t typeID,
    const talos_rt_functional_value_v1 *formals, uint64_t formalCount,
    const talos_rt_functional_value_v1 *expressions, uint64_t expressionCount,
    talos_rt_covergroup_v1 *outHandle) {
  return talos_rt_publish_coverage(
      context, applyCovergroupCreate(context, typeID, formals, formalCount,
                                     expressions, expressionCount, outHandle));
}

/// Refuses `effect`, a change of a covergroup, in the Postponed region unless
/// the running evaluation made the covergroup (IEEE 1800-2023 4.4.2.9).
static talos_rt_status checkPostponedCovergroup(talos_rt_context *context,
                                                uint64_t handle,
                                                const char *effect) {
  if (!talos_rt_runs_postponed(context))
    return TALOS_RT_OK;
  auto *frame = context->readFrame;
  if (frame && frame->objects && frame->objects->groups.count(handle))
    return TALOS_RT_OK;
  return talos_rt_refuse_postponed(context, effect);
}

constexpr const char *kChangesOption =
    "changes a covergroup option of the design";

extern "C" talos_rt_status
talos_rt_v1_covergroup_set_enabled(talos_rt_context *context,
                                   talos_rt_covergroup_v1 handle,
                                   uint64_t itemID, uint32_t enabled) {
  if (!context || enabled > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!handle)
      return TALOS_RT_NULL_HANDLE;
    if (!coverage)
      return TALOS_RT_INVALID_HANDLE;
    auto found = coverage->instances.find(handle);
    if (found == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    if (talos_rt_status refused = checkPostponedCovergroup(
            context, handle,
            enabled ? "starts a covergroup of the design"
                    : "stops a covergroup of the design");
        refused != TALOS_RT_OK)
      return refused;
    if (!itemID) {
      found->second.enabled = enabled != 0;
      return TALOS_RT_OK;
    }
    auto type = coverage->types.find(
        {found->second.typeID, found->second.configuration});
    if (type == coverage->types.end() || !coverage->schema)
      return TALOS_RT_INVALID_DESIGN;
    const talos::coverage::ResolvedFunctionalItem *resolved =
        findResolvedFunctionalItem(*coverage, found->second.typeID,
                                   found->second.configuration, itemID);
    if (!resolved ||
        std::find(type->second.items.begin(), type->second.items.end(),
                  resolved->id) == type->second.items.end())
      return TALOS_RT_INVALID_DESIGN;
    if (enabled)
      found->second.disabledItems.erase(resolved->templateItem);
    else
      found->second.disabledItems.insert(resolved->templateItem);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status
talos_rt_v1_covergroup_set_name(talos_rt_context *context,
                                talos_rt_covergroup_v1 handle,
                                talos_rt_string_v1 name) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status ownership = talos_rt_validate_string(context, name);
  if (ownership != TALOS_RT_OK)
    return ownership;
  TALOS_RT_TRY {
    std::string copied;
    talos_rt_status status = copyManagedCoverageString(name, copied);
    if (status != TALOS_RT_OK)
      return status;
    if (!talos::coverage::isValidUtf8(copied))
      return TALOS_RT_INVALID_ARGUMENT;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!handle)
      return TALOS_RT_NULL_HANDLE;
    if (!coverage)
      return TALOS_RT_INVALID_HANDLE;
    auto found = coverage->instances.find(handle);
    if (found == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    if (talos_rt_status refused =
            checkPostponedCovergroup(context, handle, kChangesOption);
        refused != TALOS_RT_OK)
      return refused;
    found->second.name = std::move(copied);
    found->second.generatedName = false;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

talos_rt_status talos_rt_covergroup_validate_option_reference(
    talos_rt_context *context, uint64_t handle, uint64_t typeID,
    uint64_t itemID, uint32_t option) {
  if (!context || ((handle == 0) == (typeID == 0)))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->schema)
      return TALOS_RT_INVALID_HANDLE;
    if (typeID) {
      if (option != TALOS_RT_COVERGROUP_OPTION_WEIGHT &&
          option != TALOS_RT_COVERGROUP_OPTION_GOAL &&
          option != TALOS_RT_COVERGROUP_OPTION_COMMENT &&
          ((option != TALOS_RT_COVERGROUP_OPTION_MERGE_INSTANCES &&
            option != TALOS_RT_COVERGROUP_OPTION_DISTRIBUTE_FIRST) ||
           itemID))
        return TALOS_RT_INVALID_ARGUMENT;
      return validateFunctionalTypeOptionOwner(*coverage, typeID, itemID);
    }
    auto instance = coverage->instances.find(handle);
    if (instance == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    const auto *item =
        itemID
            ? findResolvedFunctionalItem(*coverage, instance->second.typeID,
                                         instance->second.configuration, itemID)
            : nullptr;
    if (itemID && !item)
      return TALOS_RT_INVALID_DESIGN;
    if (option == TALOS_RT_COVERGROUP_OPTION_WEIGHT ||
        option == TALOS_RT_COVERGROUP_OPTION_GOAL ||
        option == TALOS_RT_COVERGROUP_OPTION_AT_LEAST ||
        option == TALOS_RT_COVERGROUP_OPTION_COMMENT ||
        (option == TALOS_RT_COVERGROUP_OPTION_NAME && !item) ||
        (option == TALOS_RT_COVERGROUP_OPTION_CROSS_NUM_PRINT_MISSING &&
         (!item || item->kind == talos::coverage::FunctionalItemKind::Cross)))
      return TALOS_RT_OK;
    return TALOS_RT_INVALID_ARGUMENT;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

static talos_rt_status applyCovergroupSetIntegerOption(
    talos_rt_context *context, talos_rt_covergroup_v1 handle, uint64_t itemID,
    talos_rt_covergroup_instance_option_v1 option, int64_t value) {
  if (!context || value < 0 ||
      (option != TALOS_RT_COVERGROUP_OPTION_WEIGHT &&
       option != TALOS_RT_COVERGROUP_OPTION_GOAL &&
       option != TALOS_RT_COVERGROUP_OPTION_AT_LEAST &&
       option != TALOS_RT_COVERGROUP_OPTION_CROSS_NUM_PRINT_MISSING) ||
      (option == TALOS_RT_COVERGROUP_OPTION_GOAL && value > 100) ||
      (option == TALOS_RT_COVERGROUP_OPTION_WEIGHT &&
       static_cast<uint64_t>(value) > UINT32_MAX) ||
      (option == TALOS_RT_COVERGROUP_OPTION_CROSS_NUM_PRINT_MISSING &&
       value > INT32_MAX))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!handle)
      return TALOS_RT_NULL_HANDLE;
    if (!coverage || !coverage->schema)
      return TALOS_RT_INVALID_HANDLE;
    auto found = coverage->instances.find(handle);
    if (found == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    if (talos_rt_status refused =
            checkPostponedCovergroup(context, handle, kChangesOption);
        refused != TALOS_RT_OK)
      return refused;
    FunctionalCoverageInstanceState &instance = found->second;
    auto type = coverage->types.find({instance.typeID, instance.configuration});
    if (type == coverage->types.end() || !type->second.queryMetadata)
      return TALOS_RT_INVALID_DESIGN;
    const auto &metadata = *type->second.queryMetadata;
    if (instance.itemAtLeast.size() != metadata.items.size() ||
        instance.itemGoals.size() != metadata.items.size() ||
        instance.itemWeights.size() != metadata.items.size() ||
        instance.bins.size() != metadata.bins.size())
      return TALOS_RT_INVALID_DESIGN;

    const talos::coverage::ResolvedFunctionalItem *resolved = nullptr;
    size_t itemIndex = 0;
    if (itemID) {
      resolved = findResolvedFunctionalItem(*coverage, instance.typeID,
                                            instance.configuration, itemID);
      if (!resolved)
        return TALOS_RT_INVALID_DESIGN;
      auto position = metadata.itemPositions.find(resolved->id);
      if (position == metadata.itemPositions.end())
        return TALOS_RT_INVALID_DESIGN;
      itemIndex = position->second;
      if (itemIndex >= instance.itemGoals.size() ||
          itemIndex >= instance.itemWeights.size() ||
          itemIndex >= instance.itemAtLeast.size())
        return TALOS_RT_INVALID_DESIGN;
    }

    const uint64_t unsignedValue = static_cast<uint64_t>(value);
    if (option == TALOS_RT_COVERGROUP_OPTION_CROSS_NUM_PRINT_MISSING) {
      if (resolved) {
        if (resolved->kind != talos::coverage::FunctionalItemKind::Cross)
          return TALOS_RT_INVALID_ARGUMENT;
        instance.crossNumPrintMissing[resolved->templateItem] = unsignedValue;
        instance.explicitCrossNumPrintMissingItems.insert(
            resolved->templateItem);
      } else {
        instance.groupCrossNumPrintMissing = unsignedValue;
      }
      return TALOS_RT_OK;
    }
    instance.invalidateCoverageQueries();
    if (option == TALOS_RT_COVERGROUP_OPTION_WEIGHT) {
      if (resolved)
        instance.itemWeights[itemIndex] = static_cast<uint32_t>(unsignedValue);
      else
        instance.instanceWeight = static_cast<uint32_t>(unsignedValue);
      return TALOS_RT_OK;
    }
    if (option == TALOS_RT_COVERGROUP_OPTION_GOAL) {
      if (resolved)
        instance.itemGoals[itemIndex] = static_cast<uint32_t>(unsignedValue);
      else
        instance.instanceGoal = static_cast<uint32_t>(unsignedValue);
      return TALOS_RT_OK;
    }

    auto applyAtLeast = [&](size_t index, uint64_t threshold) {
      for (size_t bin : metadata.itemBins[index])
        instance.bins[bin].atLeast = threshold;
      auto cross = instance.crossAtLeast.find(metadata.items[index].id);
      if (cross != instance.crossAtLeast.end())
        cross->second = threshold;
    };
    if (resolved) {
      instance.explicitAtLeastItems.insert(resolved->templateItem);
      instance.itemAtLeast[itemIndex] = unsignedValue;
      applyAtLeast(itemIndex, unsignedValue);
      return TALOS_RT_OK;
    }
    instance.groupAtLeast = unsignedValue;
    // Item bin lists partition the instance bins. Updating a group default
    // visits each inheriting item and bin once and preserves local overrides.
    for (size_t itemIndex = 0; itemIndex != metadata.items.size();
         ++itemIndex) {
      const auto &item = metadata.items[itemIndex];
      if (!instance.explicitAtLeastItems.count(item.templateItem)) {
        instance.itemAtLeast[itemIndex] = unsignedValue;
        applyAtLeast(itemIndex, unsignedValue);
      }
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_covergroup_set_integer_option(
    talos_rt_context *context, talos_rt_covergroup_v1 handle, uint64_t itemID,
    talos_rt_covergroup_instance_option_v1 option, int64_t value) {
  return talos_rt_publish_coverage(
      context,
      applyCovergroupSetIntegerOption(context, handle, itemID, option, value));
}

extern "C" talos_rt_status talos_rt_v1_covergroup_get_integer_option(
    talos_rt_context *context, talos_rt_covergroup_v1 handle, uint64_t itemID,
    talos_rt_covergroup_instance_option_v1 option, int64_t *outValue) {
  if (!context || !outValue ||
      (option != TALOS_RT_COVERGROUP_OPTION_WEIGHT &&
       option != TALOS_RT_COVERGROUP_OPTION_GOAL &&
       option != TALOS_RT_COVERGROUP_OPTION_AT_LEAST &&
       option != TALOS_RT_COVERGROUP_OPTION_CROSS_NUM_PRINT_MISSING &&
       !(option >= TALOS_RT_COVERGROUP_OPTION_AUTO_BIN_MAX &&
         option <= TALOS_RT_COVERGROUP_OPTION_CROSS_RETAIN_AUTO_BINS)))
    return TALOS_RT_INVALID_ARGUMENT;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  CoverageState *coverage = coverageState(context, false);
  if (!handle)
    return TALOS_RT_NULL_HANDLE;
  if (!coverage || !coverage->schema)
    return TALOS_RT_INVALID_HANDLE;
  auto found = coverage->instances.find(handle);
  if (found == coverage->instances.end())
    return TALOS_RT_INVALID_HANDLE;
  FunctionalCoverageInstanceState &instance = found->second;
  auto type = coverage->types.find({instance.typeID, instance.configuration});
  if (type == coverage->types.end() || !type->second.queryMetadata)
    return TALOS_RT_INVALID_DESIGN;

  const talos::coverage::ResolvedFunctionalItem *resolved = nullptr;
  size_t itemIndex = 0;
  if (itemID) {
    resolved = findResolvedFunctionalItem(*coverage, instance.typeID,
                                          instance.configuration, itemID);
    if (!resolved)
      return TALOS_RT_INVALID_DESIGN;
    auto position =
        type->second.queryMetadata->itemPositions.find(resolved->id);
    if (position == type->second.queryMetadata->itemPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    itemIndex = position->second;
  }

  uint64_t value = 0;
  if (option == TALOS_RT_COVERGROUP_OPTION_WEIGHT) {
    if (resolved) {
      if (itemIndex >= instance.itemWeights.size())
        return TALOS_RT_INVALID_DESIGN;
      value = instance.itemWeights[itemIndex];
    } else
      value = instance.instanceWeight;
  } else if (option == TALOS_RT_COVERGROUP_OPTION_GOAL) {
    if (resolved) {
      if (itemIndex >= instance.itemGoals.size())
        return TALOS_RT_INVALID_DESIGN;
      value = instance.itemGoals[itemIndex];
    } else
      value = instance.instanceGoal;
  } else if (option == TALOS_RT_COVERGROUP_OPTION_AT_LEAST) {
    if (resolved) {
      if (itemIndex >= instance.itemAtLeast.size())
        return TALOS_RT_INVALID_DESIGN;
      value = instance.itemAtLeast[itemIndex];
    } else
      value = instance.groupAtLeast;
  } else if (option == TALOS_RT_COVERGROUP_OPTION_CROSS_NUM_PRINT_MISSING) {
    if (resolved) {
      if (resolved->kind != talos::coverage::FunctionalItemKind::Cross)
        return TALOS_RT_INVALID_ARGUMENT;
      auto explicitValue =
          instance.crossNumPrintMissing.find(resolved->templateItem);
      value = explicitValue == instance.crossNumPrintMissing.end()
                  ? instance.groupCrossNumPrintMissing
                  : explicitValue->second;
    } else
      value = instance.groupCrossNumPrintMissing;
  } else {
    const auto &metadata = *type->second.queryMetadata;
    if (resolved && itemIndex >= metadata.itemOptions.size())
      return TALOS_RT_INVALID_DESIGN;
    const auto &construction =
        resolved ? metadata.itemOptions[itemIndex] : metadata.groupOptions;
    const bool point =
        resolved &&
        resolved->kind == talos::coverage::FunctionalItemKind::Coverpoint;
    const bool cross =
        resolved &&
        resolved->kind == talos::coverage::FunctionalItemKind::Cross;
    if (option == TALOS_RT_COVERGROUP_OPTION_AUTO_BIN_MAX) {
      if (cross)
        return TALOS_RT_INVALID_ARGUMENT;
      value = construction.autoBinMax;
    } else if (option == TALOS_RT_COVERGROUP_OPTION_DETECT_OVERLAP) {
      if (cross)
        return TALOS_RT_INVALID_ARGUMENT;
      value = construction.detectOverlap;
    } else if (option == TALOS_RT_COVERGROUP_OPTION_CROSS_RETAIN_AUTO_BINS) {
      if (point)
        return TALOS_RT_INVALID_ARGUMENT;
      value = construction.crossRetainAutoBins;
    } else {
      if (resolved)
        return TALOS_RT_INVALID_ARGUMENT;
      value = option == TALOS_RT_COVERGROUP_OPTION_PER_INSTANCE
                  ? construction.perInstance
                  : type->second.getInstCoverage;
    }
  }
  if (value > static_cast<uint64_t>(INT64_MAX))
    return TALOS_RT_INVALID_DESIGN;
  *outValue = static_cast<int64_t>(value);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_covergroup_set_string_option(
    talos_rt_context *context, talos_rt_covergroup_v1 handle, uint64_t itemID,
    talos_rt_covergroup_instance_option_v1 option, talos_rt_string_v1 value) {
  if (!context || option != TALOS_RT_COVERGROUP_OPTION_COMMENT)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status ownership = talos_rt_validate_string(context, value);
  if (ownership != TALOS_RT_OK)
    return ownership;
  TALOS_RT_TRY {
    std::string copied;
    talos_rt_status status = copyManagedCoverageString(value, copied);
    if (status != TALOS_RT_OK)
      return status;
    if (!talos::coverage::isValidUtf8(copied))
      return TALOS_RT_INVALID_ARGUMENT;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!handle)
      return TALOS_RT_NULL_HANDLE;
    if (!coverage || !coverage->schema)
      return TALOS_RT_INVALID_HANDLE;
    auto found = coverage->instances.find(handle);
    if (found == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    if (talos_rt_status refused =
            checkPostponedCovergroup(context, handle, kChangesOption);
        refused != TALOS_RT_OK)
      return refused;
    if (itemID) {
      const talos::coverage::ResolvedFunctionalItem *resolved =
          findResolvedFunctionalItem(*coverage, found->second.typeID,
                                     found->second.configuration, itemID);
      if (!resolved)
        return TALOS_RT_INVALID_DESIGN;
      found->second.comments[resolved->templateItem] = std::move(copied);
    } else
      found->second.comments[0] = std::move(copied);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_covergroup_get_string_option(
    talos_rt_gc_lane_v1 *lane, talos_rt_covergroup_v1 handle, uint64_t itemID,
    talos_rt_covergroup_instance_option_v1 option,
    talos_rt_string_v1 *outValue) {
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  if (!context || !outValue ||
      (option != TALOS_RT_COVERGROUP_OPTION_COMMENT &&
       (option != TALOS_RT_COVERGROUP_OPTION_NAME || itemID)))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!handle)
      return TALOS_RT_NULL_HANDLE;
    if (!coverage || !coverage->schema)
      return TALOS_RT_INVALID_HANDLE;
    auto found = coverage->instances.find(handle);
    if (found == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    uint64_t owner = 0;
    if (itemID) {
      const auto *item = findResolvedFunctionalItem(
          *coverage, found->second.typeID, found->second.configuration, itemID);
      if (!item)
        return TALOS_RT_INVALID_DESIGN;
      owner = item->templateItem;
    }
    const std::string *text = &found->second.name;
    const std::string empty;
    if (option == TALOS_RT_COVERGROUP_OPTION_COMMENT) {
      auto comment = found->second.comments.find(owner);
      text =
          comment == found->second.comments.end() ? &empty : &comment->second;
    }
    return talos_rt_v1_string_create(lane, text->data(), text->size(),
                                     outValue);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

static talos_rt_status applyCovergroupSetTypeIntegerOption(
    talos_rt_context *context, uint64_t typeID, uint64_t itemID,
    talos_rt_covergroup_instance_option_v1 option, int64_t value) {
  if (!context || !typeID || value < 0 ||
      (option != TALOS_RT_COVERGROUP_OPTION_WEIGHT &&
       option != TALOS_RT_COVERGROUP_OPTION_GOAL &&
       option != TALOS_RT_COVERGROUP_OPTION_MERGE_INSTANCES &&
       option != TALOS_RT_COVERGROUP_OPTION_DISTRIBUTE_FIRST) ||
      (option == TALOS_RT_COVERGROUP_OPTION_GOAL && value > 100) ||
      (option == TALOS_RT_COVERGROUP_OPTION_WEIGHT &&
       static_cast<uint64_t>(value) > UINT32_MAX) ||
      ((option == TALOS_RT_COVERGROUP_OPTION_MERGE_INSTANCES ||
        option == TALOS_RT_COVERGROUP_OPTION_DISTRIBUTE_FIRST) &&
       (itemID || value > 1)))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->schema)
      return TALOS_RT_INVALID_HANDLE;
    talos_rt_status status =
        validateFunctionalTypeOptionOwner(*coverage, typeID, itemID);
    if (status != TALOS_RT_OK)
      return status;
    if (talos_rt_status refused =
            checkPostponedCovergroup(context, 0, kChangesOption);
        refused != TALOS_RT_OK)
      return refused;

    FunctionalCoverageTypeOptions &overrides = coverage->typeOptions[typeID];
    if (option == TALOS_RT_COVERGROUP_OPTION_DISTRIBUTE_FIRST) {
      overrides.distributeFirst = value != 0;
      return TALOS_RT_OK;
    }
    const uint32_t unsignedValue = static_cast<uint32_t>(value);
    if (option == TALOS_RT_COVERGROUP_OPTION_GOAL) {
      if (itemID)
        overrides.itemGoals[itemID] = unsignedValue;
      else
        overrides.goal = unsignedValue;
    } else if (option == TALOS_RT_COVERGROUP_OPTION_WEIGHT) {
      if (itemID)
        overrides.itemWeights[itemID] = unsignedValue;
      else
        overrides.weight = unsignedValue;
    } else
      overrides.mergeInstances = value != 0;

    // Update only this owner in this type's bound configurations. Reapplying
    // all item overrides after every assignment makes initialization or a
    // sequence of item updates quadratic in the number of items.
    indexFunctionalConfigurations(*coverage);
    auto configurations = coverage->configurationsByType.find(typeID);
    if (configurations == coverage->configurationsByType.end())
      return TALOS_RT_OK;
    for (const auto &configuration : configurations->second) {
      auto bound = coverage->types.find({typeID, configuration});
      if (bound == coverage->types.end())
        continue;
      auto &type = bound->second;
      if (!itemID) {
        if (option == TALOS_RT_COVERGROUP_OPTION_GOAL)
          type.typeGoal = unsignedValue;
        else if (option == TALOS_RT_COVERGROUP_OPTION_WEIGHT)
          type.typeWeight = unsignedValue;
        else
          type.mergeInstances = value != 0;
        continue;
      }
      if (!type.queryMetadata)
        return TALOS_RT_INVALID_DESIGN;
      auto position = type.queryMetadata->templateItemPositions.find(itemID);
      if (position == type.queryMetadata->templateItemPositions.end() ||
          position->second >= type.typeItemGoals.size() ||
          position->second >= type.typeItemWeights.size())
        return TALOS_RT_INVALID_DESIGN;
      if (option == TALOS_RT_COVERGROUP_OPTION_GOAL)
        type.typeItemGoals[position->second] = unsignedValue;
      else
        type.typeItemWeights[position->second] = unsignedValue;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_covergroup_set_type_integer_option(
    talos_rt_context *context, uint64_t typeID, uint64_t itemID,
    talos_rt_covergroup_instance_option_v1 option, int64_t value) {
  return talos_rt_publish_coverage(
      context, applyCovergroupSetTypeIntegerOption(context, typeID, itemID,
                                                   option, value));
}

extern "C" talos_rt_status talos_rt_v1_covergroup_set_type_string_option(
    talos_rt_context *context, uint64_t typeID, uint64_t itemID,
    talos_rt_covergroup_instance_option_v1 option, talos_rt_string_v1 value) {
  if (!context || !typeID || option != TALOS_RT_COVERGROUP_OPTION_COMMENT)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status ownership = talos_rt_validate_string(context, value);
  if (ownership != TALOS_RT_OK)
    return ownership;
  TALOS_RT_TRY {
    std::string copied;
    talos_rt_status status = copyManagedCoverageString(value, copied);
    if (status != TALOS_RT_OK)
      return status;
    if (!talos::coverage::isValidUtf8(copied))
      return TALOS_RT_INVALID_ARGUMENT;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!coverage || !coverage->schema)
      return TALOS_RT_INVALID_HANDLE;
    status = validateFunctionalTypeOptionOwner(*coverage, typeID, itemID);
    if (status != TALOS_RT_OK)
      return status;
    if (talos_rt_status refused =
            checkPostponedCovergroup(context, 0, kChangesOption);
        refused != TALOS_RT_OK)
      return refused;
    coverage->typeOptions[typeID].comments[itemID] = std::move(copied);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status
talos_rt_v1_covergroup_sample_enabled(talos_rt_context *context,
                                      talos_rt_covergroup_v1 handle,
                                      uint32_t *outEnabled) {
  if (!context || !outEnabled)
    return TALOS_RT_INVALID_ARGUMENT;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  CoverageState *coverage = coverageState(context, false);
  if (!handle)
    return TALOS_RT_NULL_HANDLE;
  if (!coverage)
    return TALOS_RT_INVALID_HANDLE;
  auto found = coverage->instances.find(handle);
  if (found == coverage->instances.end())
    return TALOS_RT_INVALID_HANDLE;
  *outEnabled = found->second.enabled;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_covergroup_strobe_unlocked(talos_rt_context *context,
                                                    uint64_t handle,
                                                    bool &strobe) {
  if (!context || !handle)
    return TALOS_RT_INVALID_ARGUMENT;
  CoverageState *coverage = coverageState(context, false);
  if (!coverage)
    return TALOS_RT_INVALID_HANDLE;
  auto instance = coverage->instances.find(handle);
  if (instance == coverage->instances.end())
    return TALOS_RT_INVALID_HANDLE;
  strobe = instance->second.strobe;
  return TALOS_RT_OK;
}

static talos_rt_status
applyCovergroupSample(talos_rt_context *context, talos_rt_covergroup_v1 handle,
                      const talos_rt_functional_value_v1 *expressions,
                      uint64_t expressionCount) {
  if (!context || (expressionCount && !expressions))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!handle)
      return TALOS_RT_NULL_HANDLE;
    if (!coverage || !coverage->schema)
      return TALOS_RT_INVALID_HANDLE;
    auto found = coverage->instances.find(handle);
    if (found == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    FunctionalCoverageInstanceState &instance = found->second;
    auto type = coverage->types.find({instance.typeID, instance.configuration});
    if (type == coverage->types.end())
      return TALOS_RT_INVALID_DESIGN;
    if (!type->second.configurationSchema || !type->second.queryMetadata)
      return TALOS_RT_INVALID_DESIGN;
    const auto &schema = *type->second.configurationSchema;
    const auto &metadata = *type->second.queryMetadata;
    if (metadata.sampleItems.size() != metadata.items.size() ||
        metadata.binIffs.size() != instance.bins.size() ||
        metadata.binValueSets.size() != instance.bins.size())
      return TALOS_RT_INVALID_DESIGN;
    std::vector<const talos_rt_functional_value_v1 *> sampleExpressions(
        metadata.sampleExpressions.size());
    size_t supplied = 0;
    for (size_t index = 0; index != metadata.sampleExpressions.size();
         ++index) {
      const auto *entry = metadata.sampleExpressions[index];
      bool isDefault = entry->role ==
                       talos::coverage::FunctionalExpressionRole::FormalDefault;
      if (isDefault && (supplied == expressionCount ||
                        expressions[supplied].id != entry->id))
        continue;
      if (supplied == expressionCount ||
          expressions[supplied].id != entry->id ||
          !validateValue(
              context, expressions[supplied], entry->resultKind,
              entry->resultKind ==
                      talos::coverage::FunctionalExpressionResultKind::Real
                  ? 64
                  : entry->bitWidth,
              false, functionalDefaultContainerType(*coverage, entry->owner),
              functionalDefaultAggregateType(*coverage, entry->owner),
              functionalDefaultClassType(*coverage, entry->owner),
              formalValueType(*coverage, entry->owner)))
        return TALOS_RT_INVALID_DESIGN;
      sampleExpressions[index] = &expressions[supplied];
      ++supplied;
    }
    if (supplied != expressionCount)
      return TALOS_RT_INVALID_DESIGN;
    if (!instance.enabled)
      return TALOS_RT_OK;
    if (instance.transitionActive.size() != metadata.transitionSlotCount)
      return TALOS_RT_INVALID_DESIGN;

    std::vector<size_t> pendingBinIncrements;
    IndexSet<size_t> pendingExplicitBinIncrements;
    IndexMap<uint64_t, uint64_t> pendingIllegalIncrements;
    IndexMap<uint64_t, IndexMap<std::vector<uint64_t>, uint64_t>>
        pendingCrossIncrements;
    IndexMap<uint64_t, std::vector<uint64_t>> sampledBins;
    auto pendingTransitionActive = instance.transitionActive;
    auto pendingTransitionSampledItems = instance.transitionSampledItems;
    auto binIsEnabled = [&](size_t index) {
      size_t iff = metadata.binIffs[index];
      return iff == SIZE_MAX || functionalBooleanTrue(*sampleExpressions[iff]);
    };
    for (size_t itemIndex = 0; itemIndex != metadata.items.size();
         ++itemIndex) {
      const auto *item = &metadata.items[itemIndex];
      const uint64_t resolvedItem = item->id;
      if (item->kind != talos::coverage::FunctionalItemKind::Coverpoint)
        continue;
      if (instance.disabledItems.count(item->templateItem))
        continue;
      const auto &sampleItem = metadata.sampleItems[itemIndex];
      const auto *sample = sampleItem.value == SIZE_MAX
                               ? nullptr
                               : sampleExpressions[sampleItem.value];
      bool itemEnabled =
          sampleItem.iff == SIZE_MAX ||
          functionalBooleanTrue(*sampleExpressions[sampleItem.iff]);
      if (!sample || !itemEnabled)
        continue;
      // Bin arrays and transition alternatives may share a large value set.
      // Interpret it only once for this coverpoint's sample value.
      IndexMap<uint64_t, bool> matchedSets;
      auto matchesSet =
          [&](const talos::coverage::ResolvedFunctionalValueSet *set) {
            if (!set)
              return false;
            auto cached = matchedSets.find(set->id);
            if (cached != matchedSets.end())
              return cached->second;
            bool matched = valueSetMatches(schema, set, *sample);
            matchedSets.emplace(set->id, matched);
            return matched;
          };
      const bool hadPreviousTransitionSample =
          pendingTransitionSampledItems.count(resolvedItem) != 0;
      IndexSet<uint64_t> illegalBins;
      bool excluded = false;
      bool matchedNonDefault = false;
      std::vector<size_t> ordinary;
      std::vector<size_t> defaults;
      const std::vector<size_t> *exactMatches = nullptr;
      if (!sampleItem.exactStateBins.empty() &&
          !isFunctionalRealValueKind(sample->kind)) {
        uint32_t limbs = functionalLimbCount(sample->bit_width);
        FunctionalExactValueKey key(sample->bit_width);
        for (uint32_t index = 0; index != limbs; ++index) {
          uint64_t value =
              readPlaneLimb(sample->value, sample->value_size, index);
          uint64_t unknown =
              readPlaneLimb(sample->unknown, sample->value_size, index);
          uint64_t aval = sample->kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                              ? value ^ unknown
                              : value;
          key.setLimb(index, aval, unknown);
        }
        if (auto found = sampleItem.exactStateBins.find(key);
            found != sampleItem.exactStateBins.end())
          exactMatches = &found->second;
      }
      size_t other = 0, exact = 0;
      size_t exactCount = exactMatches ? exactMatches->size() : 0;
      // Both lists are in bin order. Keep that order when both indexable and
      // general value sets match the same sample.
      while (other != sampleItem.otherStateBins.size() || exact != exactCount) {
        bool exactMatch =
            exact != exactCount && (other == sampleItem.otherStateBins.size() ||
                                    (*exactMatches)[exact] <
                                        sampleItem.otherStateBins[other]);
        size_t binIndex = exactMatch ? (*exactMatches)[exact++]
                                     : sampleItem.otherStateBins[other++];
        auto &bin = instance.bins[binIndex];
        bool binEnabled = binIsEnabled(binIndex);
        if (bin.flags & talos::coverage::FunctionalBinDefault) {
          if (binEnabled &&
              (!bin.valueSet || matchesSet(metadata.binValueSets[binIndex])))
            defaults.push_back(binIndex);
          continue;
        }
        if (!exactMatch &&
            (!bin.valueSet || !matchesSet(metadata.binValueSets[binIndex])))
          continue;
        // The iff is a sampling guard, not part of the bin's value set.  A
        // matching defined bin therefore prevents fallback to default even when
        // its iff is false; only the counter update is disabled (IEEE 1800-2017
        // 19.5).
        matchedNonDefault = true;
        if (bin.flags & talos::coverage::FunctionalBinIllegal) {
          excluded = true;
          if (binEnabled)
            illegalBins.insert(bin.id);
        } else if (bin.flags & talos::coverage::FunctionalBinIgnore)
          excluded = true;
        else if (binEnabled)
          ordinary.push_back(binIndex);
      }
      // IEEE 1800-2017 19.5: default catches exactly the values associated with
      // none of the defined value bins. It is sampled only after all nondefault
      // bins, including ignore/illegal bins, have failed to match.
      if (!matchedNonDefault) {
        for (size_t binIndex : defaults) {
          auto &bin = instance.bins[binIndex];
          if (bin.flags & talos::coverage::FunctionalBinIllegal)
            illegalBins.insert(bin.id);
          else if (bin.flags & talos::coverage::FunctionalBinIgnore)
            excluded = true;
          else
            ordinary.push_back(binIndex);
        }
      }
      if (!illegalBins.empty()) {
        for (uint64_t illegalBin : illegalBins) {
          uint64_t &increment = pendingIllegalIncrements[illegalBin];
          increment = saturatingAdd(increment, 1);
        }
      } else if (!excluded) {
        for (size_t binIndex : ordinary) {
          const auto &bin = instance.bins[binIndex];
          pendingBinIncrements.push_back(binIndex);
          constexpr uint32_t omittedFromCross =
              talos::coverage::FunctionalBinDefault |
              talos::coverage::FunctionalBinDefaultSequence |
              talos::coverage::FunctionalBinIgnore |
              talos::coverage::FunctionalBinIllegal |
              talos::coverage::FunctionalBinEmpty;
          if (!(bin.flags & omittedFromCross))
            sampledBins[resolvedItem].push_back(bin.id);
        }
      }

      // State exclusions affect only state bins. IEEE 1800-2023 19.5.5 and
      // 19.5.6 explicitly require the same sampled value to continue through
      // transition matching.

      // Each active ordinal denotes the next step expected by one overlapping
      // match of a resolved finite sequence. A new match begins on every
      // enabled sample, including a sample that also advances another match.
      // Counter publication remains deferred with the rest of the sample.
      IndexSet<size_t> transitionHits;
      struct OrdinaryTransitionHit {
        size_t binIndex = 0;
        uint64_t shortestLength = UINT64_MAX;
        bool unexcluded = false;
      };
      std::vector<OrdinaryTransitionHit> ordinaryTransitionHits;
      std::vector<uint64_t> exclusionHitLengths;
      std::vector<size_t> ordinaryTransitionSlots;
      bool previousPendingRemains = false;
      for (const auto &binding : sampleItem.transitions) {
        const auto &alternative = *binding.resolved;
        const size_t binIndex = binding.bin;
        const auto *bin = &instance.bins[binIndex];
        if (bin->flags & talos::coverage::FunctionalBinEmpty)
          continue;
        if (!(bin->flags & (talos::coverage::FunctionalBinIgnore |
                            talos::coverage::FunctionalBinIllegal)) &&
            type->second.suppressedTransitionAlternatives.count(alternative.id))
          continue;
        bool binEnabled = binIsEnabled(binIndex);
        auto &active = pendingTransitionActive[binding.activeSlot];
        const bool exclusion =
            bin->flags & (talos::coverage::FunctionalBinIgnore |
                          talos::coverage::FunctionalBinIllegal);
        if (!binEnabled && !exclusion) {
          if (active)
            previousPendingRemains = true;
          continue;
        }
        // Exclusion membership is independent of iff (IEEE 1800-2023
        // 19.5.1, 19.5.5-.6). Keep matching ignored and illegal sequences even
        // when their diagnostic counter is disabled.
        const auto &templateAlternative = *binding.definition;
        auto matchesStep = [&](uint32_t ordinal) {
          const auto &step =
              schema.resolvedTransitionSteps[alternative.firstStep + ordinal];
          return matchesSet(metadata.valueSets.find(step.valueSet)->second);
        };
        bool hit = false;
        bool unexcludedHit = false;
        uint64_t shortestHit = UINT64_MAX;
        uint64_t shortestUnexcludedHit = UINT64_MAX;
        using ActiveState =
            FunctionalCoverageInstanceState::TransitionActiveState;
        using TransitionStates =
            FunctionalCoverageInstanceState::TransitionStates;
        std::shared_ptr<TransitionStates> next;
        auto retain = [&](const ActiveState &state, bool fromPrevious) {
          if (!next)
            next = std::make_shared<TransitionStates>();
          next->insert(state);
          previousPendingRemains |= fromPrevious;
        };
        auto advance = [&](const ActiveState &activeState,
                           bool fromPrevious) -> bool {
          ActiveState sampledState = activeState;
          if (sampleItem.transitionLengthLimit)
            sampledState.samplesConsumed =
                std::min(sampleItem.transitionLengthLimit,
                         saturatingAdd(sampledState.samplesConsumed, 1));
          auto recordHit = [&] {
            hit = true;
            shortestHit = std::min(shortestHit, sampledState.samplesConsumed);
            if (!sampledState.excluded) {
              unexcludedHit = true;
              shortestUnexcludedHit =
                  std::min(shortestUnexcludedHit, sampledState.samplesConsumed);
            }
          };
          const uint32_t ordinal = activeState.ordinal;
          const uint64_t repetitionsConsumed = activeState.repetitionsConsumed;
          // A terminal nonconsecutive repetition remains a complete match on
          // every later sample until its repeated value occurs again. Model
          // that trailing !value[*0:$] state with the terminal ordinal and
          // the repeated step as its gap-forbidden ordinal.
          if (ordinal == alternative.stepCount) {
            if (activeState.gapForbiddenOrdinal >= alternative.stepCount ||
                repetitionsConsumed ||
                resolvedTransitionRepetition(schema.transitionSteps,
                                             templateAlternative, alternative,
                                             activeState.gapForbiddenOrdinal) !=
                    talos::coverage::TransitionRepetitionKind::Nonconsecutive)
              return false;
            if (!matchesStep(activeState.gapForbiddenOrdinal)) {
              recordHit();
              retain(sampledState, fromPrevious);
            }
            return true;
          }
          if (ordinal >= alternative.stepCount)
            return false;
          const auto &step =
              schema.resolvedTransitionSteps[alternative.firstStep + ordinal];
          const auto repetition = resolvedTransitionRepetition(
              schema.transitionSteps, templateAlternative, alternative,
              ordinal);
          if (repetition != talos::coverage::TransitionRepetitionKind::Once &&
              repetition !=
                  talos::coverage::TransitionRepetitionKind::Consecutive &&
              repetition != talos::coverage::TransitionRepetitionKind::Goto &&
              repetition !=
                  talos::coverage::TransitionRepetitionKind::Nonconsecutive)
            return false;
          if (!step.lowerBound || step.upperBound < step.lowerBound ||
              repetitionsConsumed >= step.upperBound)
            return false;
          bool matched = matchesStep(ordinal);
          if (activeState.gapForbiddenOrdinal != UINT32_MAX) {
            if (activeState.gapForbiddenOrdinal >= alternative.stepCount)
              return false;
            // A nonconsecutive suffix may wait through values that also
            // match its following step. Preserve both choices (19.5.2).
            if (!matchesStep(activeState.gapForbiddenOrdinal))
              retain(sampledState, fromPrevious);
          } else if (!matched &&
                     (repetition ==
                          talos::coverage::TransitionRepetitionKind::Goto ||
                      repetition == talos::coverage::TransitionRepetitionKind::
                                        Nonconsecutive)) {
            retain(sampledState, fromPrevious);
          }
          if (!matched)
            return true;
          const uint64_t consumed = repetitionsConsumed + 1;
          if (consumed >= step.lowerBound) {
            if (ordinal + 1 == alternative.stepCount) {
              recordHit();
              if (repetition ==
                  talos::coverage::TransitionRepetitionKind::Nonconsecutive)
                retain({alternative.stepCount, ordinal, 0, activeState.excluded,
                        sampledState.samplesConsumed},
                       fromPrevious);
            } else
              retain({ordinal + 1,
                      repetition == talos::coverage::TransitionRepetitionKind::
                                        Nonconsecutive
                          ? ordinal
                          : UINT32_MAX,
                      0, activeState.excluded, sampledState.samplesConsumed},
                     fromPrevious);
          }
          if (consumed < step.upperBound)
            retain({ordinal, UINT32_MAX, consumed, activeState.excluded,
                    sampledState.samplesConsumed},
                   fromPrevious);
          return true;
        };
        if (active)
          for (const ActiveState &state : *active)
            if (!advance(state, true))
              return TALOS_RT_INVALID_DESIGN;
        if (!advance({0, UINT32_MAX, 0, false}, false))
          return TALOS_RT_INVALID_DESIGN;
        active = std::move(next);
        if (!(bin->flags & (talos::coverage::FunctionalBinIgnore |
                            talos::coverage::FunctionalBinIllegal)))
          ordinaryTransitionSlots.push_back(binding.activeSlot);
        if (hit) {
          if (bin->flags & (talos::coverage::FunctionalBinIgnore |
                            talos::coverage::FunctionalBinIllegal)) {
            transitionHits.insert(binIndex);
            exclusionHitLengths.push_back(shortestHit);
          } else {
            ordinaryTransitionHits.push_back(
                {binIndex, shortestUnexcludedHit, unexcludedHit});
          }
        }
      }
      const uint64_t shortestExclusion =
          exclusionHitLengths.empty()
              ? UINT64_MAX
              : *std::min_element(exclusionHitLengths.begin(),
                                  exclusionHitLengths.end());
      if (!exclusionHitLengths.empty()) {
        // An exclusion word that ends on this sample taints every live
        // ordinary prefix containing that suffix. Keep the taint with the
        // overlapping matcher state so a longer ordinary word cannot be
        // counted after the ignored or illegal subsequence has completed.
        for (size_t slot : ordinaryTransitionSlots) {
          auto &active = pendingTransitionActive[slot];
          if (!active || !std::any_of(active->begin(), active->end(),
                                      [&](const auto &state) {
                                        return !state.excluded &&
                                               state.samplesConsumed >=
                                                   shortestExclusion;
                                      }))
            continue;
          auto tainted = std::make_shared<
              FunctionalCoverageInstanceState::TransitionStates>();
          for (auto state : *active) {
            if (state.samplesConsumed >= shortestExclusion)
              state.excluded = true;
            tainted->insert(std::move(state));
          }
          active = std::move(tainted);
        }
      }
      for (const OrdinaryTransitionHit &hit : ordinaryTransitionHits) {
        bool excluded = !hit.unexcluded;
        excluded |= !exclusionHitLengths.empty() &&
                    shortestExclusion <= hit.shortestLength;
        if (!excluded)
          transitionHits.insert(hit.binIndex);
      }
      if (hadPreviousTransitionSample && transitionHits.empty() &&
          !previousPendingRemains) {
        for (size_t binIndex : sampleItem.defaultTransitionBins)
          if (binIsEnabled(binIndex))
            pendingBinIncrements.push_back(binIndex);
      }
      pendingTransitionSampledItems.insert(resolvedItem);
      for (size_t binIndex : transitionHits) {
        const auto &bin = instance.bins[binIndex];
        if (!binIsEnabled(binIndex))
          continue;
        if (bin.flags & talos::coverage::FunctionalBinIllegal) {
          uint64_t &increment = pendingIllegalIncrements[bin.id];
          increment = saturatingAdd(increment, 1);
        } else if (!(bin.flags & talos::coverage::FunctionalBinIgnore)) {
          pendingBinIncrements.push_back(binIndex);
          sampledBins[resolvedItem].push_back(bin.id);
        }
      }
    }
    for (const FunctionalCoverageCrossState &cross : type->second.crosses) {
      if (instance.disabledItems.count(cross.templateItem) ||
          (cross.automaticBinCount.empty() && cross.explicitBins.empty()))
        continue;
      auto crossItem = metadata.itemPositions.find(cross.id);
      if (crossItem == metadata.itemPositions.end())
        return TALOS_RT_INVALID_DESIGN;
      size_t crossIff = metadata.sampleItems[crossItem->second].iff;
      bool crossEnabled = crossIff == SIZE_MAX ||
                          functionalBooleanTrue(*sampleExpressions[crossIff]);
      if (!crossEnabled)
        continue;

      std::vector<const std::vector<uint64_t> *> targetHits;
      targetHits.reserve(cross.targets.size());
      for (uint64_t target : cross.targets) {
        auto hits = sampledBins.find(target);
        if (hits == sampledBins.end() || hits->second.empty())
          break;
        targetHits.push_back(&hits->second);
      }
      // A missing target makes the entire Cartesian product empty, even when
      // an earlier prefix would exceed the resource limit. Check that first.
      if (targetHits.size() != cross.targets.size())
        continue;
      size_t tupleCount = 1;
      for (const auto *hits : targetHits) {
        if (tupleCount > SIZE_MAX / hits->size())
          return TALOS_RT_OUT_OF_RESOURCES;
        tupleCount *= hits->size();
      }
      // Decode each complete tuple directly. Growing and copying every
      // intermediate prefix was quadratic in arity for a single tuple.
      std::vector<uint64_t> tuple(cross.targets.size());
      for (size_t encodedTuple = 0; encodedTuple != tupleCount;
           ++encodedTuple) {
        size_t remainder = encodedTuple;
        for (size_t reverse = targetHits.size(); reverse != 0; --reverse) {
          size_t ordinal = reverse - 1;
          tuple[ordinal] =
              (*targetHits[ordinal])[remainder % targetHits[ordinal]->size()];
          remainder /= targetHits[ordinal]->size();
        }
        bool selectedByExplicitBin = false;
        bool ignored = false;
        IndexSet<uint64_t> illegalBins;
        IndexSet<size_t> ordinaryBins;
        for (const auto &explicitBin : cross.explicitBins) {
          const bool selected =
              explicitBin.selection
                  ? explicitBin.selection->matches(explicitBin.selectionRoot,
                                                   tuple)
                  : std::any_of(
                        explicitBin.alternatives.begin(),
                        explicitBin.alternatives.end(),
                        [&](const auto &rectangle) {
                          return std::all_of(
                              rectangle.constraints.begin(),
                              rectangle.constraints.end(),
                              [&](const auto &constraint) {
                                return constraint.targetOrdinal <
                                           tuple.size() &&
                                       std::binary_search(
                                           constraint.selectedTargetBins
                                               .begin(),
                                           constraint.selectedTargetBins.end(),
                                           tuple[constraint.targetOrdinal]);
                              });
                        });
          if (!selected)
            continue;
          selectedByExplicitBin = true;
          auto binPosition = metadata.binPositions.find(explicitBin.bin);
          if (binPosition == metadata.binPositions.end())
            return TALOS_RT_INVALID_DESIGN;
          size_t binIndex = binPosition->second;
          const auto *bin = &instance.bins[binIndex];
          bool binEnabled = binIsEnabled(binIndex);
          // The iff guards this bin's counter, not its tuple selection. A
          // selected tuple therefore remains owned by the explicit bin and
          // cannot fall through to an automatic bin when the guard is false,
          // and a guarded ignore or illegal bin still excludes it; a disabled
          // illegal bin only skips its run-time error (IEEE 1800-2023 19.5,
          // 19.6.2-19.6.3).
          if (bin->flags & talos::coverage::FunctionalBinIllegal) {
            if (binEnabled)
              illegalBins.insert(bin->id);
            else
              ignored = true;
          } else if (bin->flags & talos::coverage::FunctionalBinIgnore) {
            ignored = true;
          } else if (binEnabled) {
            ordinaryBins.insert(binIndex);
          }
        }
        // IEEE 1800-2023 19.6.2-19.6.3: illegal selections take precedence
        // over ignored and ordinary cross bins, and ignored selections take
        // precedence over ordinary bins. Both kinds are outside the coverage
        // denominator but continue to own their selected tuples.
        if (!illegalBins.empty()) {
          // One cross bin is hit at most once per sample even when overlapping
          // coverpoint bins produce more than one selected tuple.
          for (uint64_t illegalBin : illegalBins)
            pendingIllegalIncrements.try_emplace(illegalBin, 1);
        } else if (ignored) {
          continue;
        } else if (selectedByExplicitBin) {
          for (size_t binIndex : ordinaryBins)
            pendingExplicitBinIncrements.insert(binIndex);
        } else if (!cross.automaticBinCount.empty()) {
          auto &counter = pendingCrossIncrements[cross.id][tuple];
          counter = saturatingAdd(counter, 1);
        }
      }
    }

    pendingBinIncrements.insert(pendingBinIncrements.end(),
                                pendingExplicitBinIncrements.begin(),
                                pendingExplicitBinIncrements.end());

    // Build every allocation-bearing update before publishing any counter. A
    // failed sample is therefore recoverable and cannot leave coverpoints,
    // sparse cross tuples, and illegal-bin diagnostics describing different
    // subsets of the same atomic sample.
    decltype(instance.crossTuples)::InsertionBatch stagedCrosses(
        instance.crossTuples);
    // Inner batches must roll back before the outer batch removes newly
    // created cross tables. Their leaves keep existing counter addresses
    // stable.
    std::vector<FunctionalCoverageCrossTupleCounters::InsertionBatch>
        stagedTuples;
    stagedTuples.reserve(pendingCrossIncrements.size());
    std::vector<std::pair<FunctionalCoverageCrossTupleState *, uint64_t>>
        pendingTupleIncrements;
    for (const auto &[crossID, increments] : pendingCrossIncrements) {
      auto cross = stagedCrosses.emplace(crossID).first;
      stagedTuples.emplace_back(cross->second);
      for (const auto &[tuple, increment] : increments) {
        auto counter = stagedTuples.back().emplace(tuple).first;
        pendingTupleIncrements.emplace_back(&counter->second, increment);
      }
    }

    std::vector<talos::coverage::IllegalBinDiagnostic> pendingNewDiagnostics;
    std::vector<std::pair<size_t, uint64_t>> pendingDiagnosticIncrements;
    std::vector<std::string> pendingIllegalHierarchies;
    pendingIllegalHierarchies.reserve(pendingIllegalIncrements.size());
    const talos::coverage::UUID currentRun = makeRunUUID(context, *coverage);
    auto *diagnostics = pendingIllegalIncrements.empty()
                            ? nullptr
                            : &indexFunctionalDiagnostics(*coverage);
    for (const auto &[bin, increment] : pendingIllegalIncrements) {
      auto resolvedBin = metadata.binPositions.find(bin);
      if (resolvedBin == metadata.binPositions.end())
        return TALOS_RT_INVALID_DESIGN;
      pendingIllegalHierarchies.push_back(
          metadata.bins[resolvedBin->second].hierarchy);
      auto diagnostic = diagnostics->positions.find(
          std::make_tuple(currentRun, bin, handle, context->schedulerTime));
      if (diagnostic == diagnostics->positions.end())
        pendingNewDiagnostics.push_back({currentRun, bin, handle,
                                         context->schedulerTime, increment,
                                         "illegal bin sampled", 0});
      else
        pendingDiagnosticIncrements.emplace_back(diagnostic->second, increment);
    }
    if (diagnostics) {
      auto &rows = diagnostics->rows;
      if (pendingNewDiagnostics.size() > rows.max_size() - rows.size())
        return TALOS_RT_OUT_OF_RESOURCES;
      const size_t required = rows.size() + pendingNewDiagnostics.size();
      if (required > rows.capacity()) {
        const size_t grown =
            rows.capacity() +
            std::min(rows.capacity(), rows.max_size() - rows.capacity());
        rows.reserve(std::max(required, grown));
      }
    }

    for (auto &batch : stagedTuples)
      batch.commit();
    stagedCrosses.commit();
    // Sampling only revokes results that a query has saved.
    if ((instance.groupCoverageQuery || !instance.itemCoverageQueries.empty()) &&
        (!pendingTupleIncrements.empty() || !pendingBinIncrements.empty()))
      instance.invalidateCoverageQueries();
    for (const auto &[counter, increment] : pendingTupleIncrements) {
      if (increment > UINT64_MAX - counter->count) {
        counter->count = UINT64_MAX;
        counter->overflow = true;
      } else
        counter->count += increment;
    }
    instance.transitionActive.swap(pendingTransitionActive);
    instance.transitionSampledItems.swap(pendingTransitionSampledItems);
    for (size_t binIndex : pendingBinIncrements) {
      auto &bin = instance.bins[binIndex];
      if (bin.count == UINT64_MAX)
        bin.overflow = true;
      else
        ++bin.count;
    }
    for (const auto &[position, increment] : pendingDiagnosticIncrements) {
      auto &diagnostic = diagnostics->rows[position];
      if (increment > UINT64_MAX - diagnostic.count) {
        diagnostic.count = UINT64_MAX;
        diagnostic.flags |= talos::coverage::IllegalBinDiagnosticOverflow;
      } else
        diagnostic.count += increment;
    }
    for (auto &diagnostic : pendingNewDiagnostics)
      diagnostics->rows.push_back(std::move(diagnostic));
    for (const std::string &hierarchy : pendingIllegalHierarchies)
      std::fprintf(stderr,
                   "ERROR: functional coverage illegal bin '%s' sampled at "
                   "simulation time %llu\n",
                   hierarchy.c_str(),
                   static_cast<unsigned long long>(context->schedulerTime));
    if (!pendingIllegalHierarchies.empty())
      latchSchedulerErrorUnlocked(context);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_covergroup_sample(
    talos_rt_context *context, talos_rt_covergroup_v1 handle,
    const talos_rt_functional_value_v1 *expressions, uint64_t expressionCount) {
  return talos_rt_publish_coverage(
      context,
      applyCovergroupSample(context, handle, expressions, expressionCount));
}

extern "C" talos_rt_status talos_rt_v1_covergroup_formal_read(
    talos_rt_context *context, talos_rt_covergroup_v1 handle, uint64_t formalID,
    talos_rt_functional_value_kind_v1 kind, uint64_t bitWidth,
    uint64_t valueSize, const uint8_t *globalValue,
    const uint8_t *globalUnknown, uint64_t globalBitCount, void *outValue,
    void *outUnknown) {
  if (!context || !formalID || !outValue)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!handle)
      return TALOS_RT_NULL_HANDLE;
    if (!coverage || !coverage->schema)
      return TALOS_RT_INVALID_HANDLE;
    auto found = coverage->instances.find(handle);
    if (found == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    auto position = found->second.formals.find(formalID);
    if (position == found->second.formals.end())
      return TALOS_RT_INVALID_DESIGN;
    const FunctionalCoverageValue &formal = position->second;
    bool covergroup =
        formal.resultKind ==
        talos::coverage::FunctionalExpressionResultKind::Covergroup;
    bool process = formal.resultKind ==
                   talos::coverage::FunctionalExpressionResultKind::Process;
    bool virtualInterface =
        formal.resultKind ==
        talos::coverage::FunctionalExpressionResultKind::VirtualInterface;
    bool semaphore = formal.resultKind ==
                     talos::coverage::FunctionalExpressionResultKind::Semaphore;
    bool mailbox = formal.resultKind ==
                   talos::coverage::FunctionalExpressionResultKind::Mailbox;
    auto validHandle = [&](uint64_t word) {
      if (semaphore || mailbox) {
        auto *object = talos_rt_object_from_managed_word(word);
        return talos_rt_managed_word_from_object(object) == word &&
               (semaphore
                    ? validateSemaphoreFormal(context, object)
                    : validateContainerFormal(
                          context, object,
                          functionalDefaultContainerType(*coverage, formalID)));
      }
      return process ? validateProcessFormal(context, word)
             : virtualInterface
                 ? validateVirtualInterfaceFormal(
                       context, word, formalValueType(*coverage, formalID))
                 : validateCovergroupFormal(
                       context, word, formalValueType(*coverage, formalID));
    };
    auto loadReference = [&](uint64_t width, uint64_t size, uint32_t fourState,
                             uint32_t valueKind, void *value, void *unknown) {
      const uint8_t *stateValue =
          globalValue ? globalValue
          : context->nativeStateValue
              ? context->nativeStateValue
              : reinterpret_cast<const uint8_t *>(context->stateValue.data());
      const uint8_t *stateUnknown =
          globalValue ? globalUnknown
          : context->nativeStateUnknown
              ? context->nativeStateUnknown
              : reinterpret_cast<const uint8_t *>(context->stateUnknown.data());
      uint64_t stateBits = globalValue ? globalBitCount
                           : context->nativeStateValue
                               ? context->nativeStateBitCount
                               : context->stateValue.size() * uint64_t{64};
      return talos_rt_v1_argument_ref_load(
          context, stateValue, stateUnknown, stateBits, formal.owner,
          formal.payload, formal.argumentRefKind, width, size, fourState,
          valueKind, value, unknown);
    };
    if (kind == TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF) {
      if ((formal.kind != TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF &&
           formal.kind != TALOS_RT_FUNCTIONAL_VALUE_MANAGED_AGGREGATE) ||
          bitWidth != 192 || valueSize != 24 || outUnknown)
        return TALOS_RT_INVALID_DESIGN;
      if (covergroup || process || virtualInterface || semaphore || mailbox) {
        uint64_t word = 0;
        talos_rt_status status =
            loadReference(64, 8, 0,
                          semaphore || mailbox ? TALOS_RT_ARGUMENT_VALUE_CLASS
                                               : TALOS_RT_ARGUMENT_VALUE_BITS,
                          &word, nullptr);
        if (status != TALOS_RT_OK)
          return status;
        if (!validHandle(word))
          return TALOS_RT_INVALID_HANDLE;
      }
      std::array<uint64_t, 3> reference{
          talos_rt_managed_word_from_object(formal.owner), formal.payload,
          formal.kind == TALOS_RT_FUNCTIONAL_VALUE_MANAGED_AGGREGATE
              ? uint64_t{2}
              : formal.argumentRefKind};
      std::memcpy(outValue, reference.data(), sizeof(reference));
      return TALOS_RT_OK;
    }
    bool string = formal.resultKind ==
                  talos::coverage::FunctionalExpressionResultKind::String;
    bool container = formal.resultKind ==
                     talos::coverage::FunctionalExpressionResultKind::Container;
    bool classHandle =
        formal.resultKind ==
        talos::coverage::FunctionalExpressionResultKind::ClassHandle;
    bool chandle = formal.resultKind ==
                   talos::coverage::FunctionalExpressionResultKind::Chandle;
    bool event = formal.resultKind ==
                 talos::coverage::FunctionalExpressionResultKind::Event;
    if (talos::coverage::isRealResultKind(formal.resultKind)) {
      uint32_t expected =
          formal.resultKind ==
                  talos::coverage::FunctionalExpressionResultKind::ShortReal
              ? TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL
              : TALOS_RT_FUNCTIONAL_VALUE_REAL;
      uint32_t width =
          talos::coverage::getRealResultBitWidth(formal.resultKind);
      if (kind != expected || bitWidth != width || valueSize != width / 8 ||
          outUnknown)
        return TALOS_RT_INVALID_DESIGN;
    } else if (chandle || event || covergroup || process || virtualInterface) {
      if (kind != (virtualInterface
                       ? TALOS_RT_FUNCTIONAL_VALUE_VIRTUAL_INTERFACE
                   : process    ? TALOS_RT_FUNCTIONAL_VALUE_PROCESS
                   : covergroup ? TALOS_RT_FUNCTIONAL_VALUE_COVERGROUP
                   : event      ? TALOS_RT_FUNCTIONAL_VALUE_EVENT
                                : TALOS_RT_FUNCTIONAL_VALUE_CHANDLE) ||
          bitWidth != 64 || valueSize != 8 || outUnknown)
        return TALOS_RT_INVALID_DESIGN;
    } else if (container || classHandle || semaphore || mailbox) {
      uint32_t expected = mailbox     ? TALOS_RT_FUNCTIONAL_VALUE_MAILBOX
                          : semaphore ? TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE
                          : classHandle
                              ? TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE
                              : TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER;
      if (kind != expected || bitWidth != 64 || valueSize != 8 || outUnknown)
        return TALOS_RT_INVALID_DESIGN;
    } else if (string) {
      if (kind != TALOS_RT_FUNCTIONAL_VALUE_STRING ||
          bitWidth != sizeof(talos_rt_string_v1) * 8 ||
          valueSize != sizeof(talos_rt_string_v1) || outUnknown)
        return TALOS_RT_INVALID_DESIGN;
    } else if (isFunctionalRealValueKind(kind) ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_STRING ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_MAILBOX ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_CHANDLE ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_EVENT ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_COVERGROUP ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_PROCESS ||
               kind == TALOS_RT_FUNCTIONAL_VALUE_VIRTUAL_INTERFACE ||
               formal.bitWidth != bitWidth || formal.valueSize != valueSize)
      return TALOS_RT_INVALID_DESIGN;
    uint32_t storedKind = formal.kind;
    if (storedKind == TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF) {
      uint32_t fourState = kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE;
      if (kind != TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL && !fourState &&
          !isFunctionalRealValueKind(kind) && !string && !container &&
          !classHandle && !chandle && !event && !covergroup && !process &&
          !virtualInterface && !semaphore && !mailbox)
        return TALOS_RT_INVALID_ARGUMENT;
      if (covergroup || process || virtualInterface || semaphore || mailbox) {
        uint64_t word = 0;
        talos_rt_status status =
            loadReference(64, 8, 0,
                          semaphore || mailbox ? TALOS_RT_ARGUMENT_VALUE_CLASS
                                               : TALOS_RT_ARGUMENT_VALUE_BITS,
                          &word, nullptr);
        if (status != TALOS_RT_OK)
          return status;
        if (!validHandle(word))
          return TALOS_RT_INVALID_HANDLE;
        std::memcpy(outValue, &word, sizeof(word));
        return TALOS_RT_OK;
      }
      return loadReference(bitWidth, valueSize, fourState,
                           string ? TALOS_RT_ARGUMENT_VALUE_STRING
                           : container || classHandle
                               ? TALOS_RT_ARGUMENT_VALUE_CLASS
                               : TALOS_RT_ARGUMENT_VALUE_BITS,
                           outValue, outUnknown);
    }
    if (storedKind != kind ||
        (kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE && !outUnknown))
      return TALOS_RT_INVALID_DESIGN;
    if (container || classHandle || semaphore || mailbox) {
      uint64_t word = talos_rt_managed_word_from_object(formal.owner);
      std::memcpy(outValue, &word, sizeof(word));
    } else if (string) {
      talos_rt_status status =
          talos_rt_validate_string(context, formal.payload);
      if (status != TALOS_RT_OK)
        return status;
      std::memcpy(outValue, &formal.payload, sizeof(formal.payload));
    } else if (chandle || event || covergroup || process || virtualInterface)
      std::memcpy(outValue, &formal.payload, sizeof(formal.payload));
    else
      std::memcpy(outValue, formal.value.data(),
                  static_cast<size_t>(valueSize));
    if (outUnknown) {
      std::memset(outUnknown, 0, static_cast<size_t>(valueSize));
      if (!formal.unknown.empty())
        std::memcpy(outUnknown, formal.unknown.data(),
                    static_cast<size_t>(valueSize));
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}
