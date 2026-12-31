//===- VPIArrays.cpp - Array value transfer -------------------------------===//
//
// vpi_get_value_array / vpi_put_value_array and their helpers.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "ProcessShared.h"
#include "WakeupCheck.h"

#include <new>

using namespace talos::runtime::vpi;

struct VPIArrayDimension {
  int64_t left = 0;
  int64_t right = 0;
  uint64_t extent = 0;
};

bool checkedArrayProduct(size_t left, size_t right, size_t &result) {
  if (right != 0 && left > std::numeric_limits<size_t>::max() / right)
    return false;
  result = left * right;
  return true;
}

uint64_t signExtendArrayElement(uint64_t value, uint64_t width) {
  if (width == 0 || width >= 64 || (value & (uint64_t{1} << (width - 1))) == 0)
    return value;
  return value | (~uint64_t{0} << width);
}

bool prepareArrayElement(__vpiHandle *source,
                         talos::reflection::VPIIndexedAccessKind accessKind,
                         uint32_t rootType,
                         const std::vector<VPISelectionStep> &baseSteps,
                         const std::vector<VPIArrayDimension> &dimensions,
                         uint64_t flattened, __vpiHandle &element,
                         talos_rt_design_info_v1 &info) {
  std::vector<int64_t> coordinates(dimensions.size());
  for (size_t dimension = dimensions.size(); dimension != 0;) {
    --dimension;
    const VPIArrayDimension &range = dimensions[dimension];
    const uint64_t ordinal = flattened % range.extent;
    flattened /= range.extent;
    coordinates[dimension] = range.left >= range.right
                                 ? range.left - static_cast<int64_t>(ordinal)
                                 : range.left + static_cast<int64_t>(ordinal);
  }
  if (flattened != 0)
    return false;
  std::vector<VPISelectionStep> selected = baseSteps;
  selected.reserve(baseSteps.size() + coordinates.size());
  for (int64_t index : coordinates)
    if (!appendIndexedSelection(source, accessKind, index, selected))
      return false;
  if (selected.empty() || !indexedInfoForSteps(source, selected, info))
    return false;

  element.owner = source->owner;
  element.kind = VPIHandleKind::Object;
  element.form = VPIObjectForm::Indexed;
  element.cursor = source->cursor;
  element.semanticCursor = selected.back().semanticType;
  element.exactVpiType = selected.back().exactVpiType;
  element.statement = source->statement;
  element.classDefinitionOrigin = source->classDefinitionOrigin;
  element.dynamicObject = source->dynamicObject;
  element.dynamicIdentity = source->dynamicIdentity;
  element.frameActivation = source->frameActivation;
  element.localDeclarationID = source->localDeclarationID;
  element.suppressSemanticDimension = selected.back().suppressSemanticDimension;
  element.selectionRootType = rootType;
  element.selectionAccessKind = accessKind;
  element.selectionBitOffset = selected.back().bitOffset;
  element.selectionSteps = std::move(selected);
  element.hasInfo = true;
  element.info = info;
  return true;
}

void *arrayValueCallerBuffer(p_vpi_arrayvalue value) {
  switch (value->format) {
  case vpiIntVal:
    return value->value.integers;
  case vpiShortIntVal:
    return value->value.shortints;
  case vpiLongIntVal:
    return value->value.longints;
  case vpiRawTwoStateVal:
  case vpiRawFourStateVal:
    return value->value.rawvals;
  case vpiVectorVal:
    return value->value.vectors;
  case vpiTimeVal:
    return value->value.times;
  case vpiRealVal:
    return value->value.reals;
  case vpiShortRealVal:
    return value->value.shortreals;
  default:
    return nullptr;
  }
}

void clearArrayValuePointer(p_vpi_arrayvalue value) {
  switch (value->format) {
  case vpiIntVal:
    value->value.integers = nullptr;
    return;
  case vpiShortIntVal:
    value->value.shortints = nullptr;
    return;
  case vpiLongIntVal:
    value->value.longints = nullptr;
    return;
  case vpiVectorVal:
    value->value.vectors = nullptr;
    return;
  case vpiTimeVal:
    value->value.times = nullptr;
    return;
  case vpiRealVal:
    value->value.reals = nullptr;
    return;
  case vpiShortRealVal:
    value->value.shortreals = nullptr;
    return;
  case vpiRawTwoStateVal:
  case vpiRawFourStateVal:
  default:
    value->value.rawvals = nullptr;
    return;
  }
}

void failArrayValueQuery(VPIState *state, p_vpi_arrayvalue destination,
                         const char *message, int level = vpiError) {
  if (destination)
    clearArrayValuePointer(destination);
  setError(state, message, level);
}

struct VPIArraySection {
  __vpiHandle first;
  talos_rt_design_info_v1 info{};
  uint64_t stride = 0;
};

// Both array routines use the declared left-to-right order, advancing the
// rightmost unpacked index first (lrm-2023.txt:73853–73863).
static bool resolveVPIArraySection(__vpiHandle *source,
                                   const PLI_INT32 *indices, PLI_UINT32 num,
                                   VPIArraySection &section,
                                   PLI_INT32 argumentError) {
  VPIState *state = source->owner;
  if (source->kind != VPIHandleKind::Object || source->classDefinitionOrigin ||
      (source->form != VPIObjectForm::Design &&
       source->form != VPIObjectForm::Indexed)) {
    setError(state, "VPI array query requires static design storage");
    return false;
  }
  const uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
  if (sourceType != vpiRegArray && sourceType != vpiNetArray &&
      sourceType != vpiInterconnectArray) {
    setError(state, "VPI array query requires an unpacked array object",
             argumentError);
    return false;
  }
  if (num == 0 || !indices) {
    setError(state, "VPI array query requires a start index and values");
    return false;
  }
  const auto *access = talos::reflection::findVPIIndexedAccess(sourceType);
  const auto accessKind =
      source->form == VPIObjectForm::Indexed ? source->selectionAccessKind
      : access                               ? access->accessKind
               : talos::reflection::VPIIndexedAccessKind::RelationElement;
  if (!access ||
      accessKind == talos::reflection::VPIIndexedAccessKind::RelationElement) {
    setError(state, "VPI array query has no fixed storage geometry",
             argumentError);
    return false;
  }
  const uint32_t rootType = source->form == VPIObjectForm::Indexed
                                ? source->selectionRootType
                                : sourceType;
  std::vector<VPISelectionStep> baseSteps;
  std::vector<VPIArrayDimension> dimensions;
  TALOS_RT_TRY {
    if (source->form == VPIObjectForm::Indexed)
      baseSteps = source->selectionSteps;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI array selection", vpiSystem);
    return false;
  }

  talos_rt_design_info_v1 object{};
  if (!infoFor(source, object) || object.type_offset == 0) {
    setError(state, "VPI array storage metadata is unavailable", vpiInternal);
    return false;
  }
  talos_rt_design_cursor_v1 physical{
      baseSteps.empty() ? object.type_offset
                        : baseSteps.back().physicalType.offset};
  talos_rt_design_type_info_v1 elementType{};
  uint64_t elementCount = 1;
  TALOS_RT_TRY {
    for (;;) {
      if (talos_rt_cached_design_type_info(state->context, physical,
                                           &elementType) != TALOS_RT_OK) {
        setError(state, "VPI array type metadata is invalid", vpiInternal);
        return false;
      }
      if (elementType.kind != TALOS_RT_DESIGN_TYPE_ARRAY ||
          (elementType.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0)
        break;
      uint64_t ignored = 0, extent = 0;
      if (!sourceIndexOrdinal(elementType.range_left, elementType.range_right,
                              elementType.range_left, ignored, extent) ||
          extent == 0 || elementCount > UINT64_MAX / extent) {
        setError(state, "VPI array range metadata is invalid", vpiInternal);
        return false;
      }
      dimensions.push_back(
          {elementType.range_left, elementType.range_right, extent});
      section.stride = elementType.bit_width / extent;
      elementCount *= extent;
      physical = elementType.element_type;
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI array geometry", vpiSystem);
    return false;
  }
  if (dimensions.empty() || elementType.bit_width == 0 ||
      ((elementType.kind == TALOS_RT_DESIGN_TYPE_STRUCT ||
        elementType.kind == TALOS_RT_DESIGN_TYPE_UNION) &&
       (elementType.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0)) {
    setError(state, "VPI array element is not a packed static value",
             argumentError);
    return false;
  }

  uint64_t first = 0;
  for (size_t dimension = 0; dimension != dimensions.size(); ++dimension) {
    uint64_t ordinal = 0, extent = 0;
    const VPIArrayDimension &range = dimensions[dimension];
    if (!sourceIndexOrdinal(range.left, range.right, indices[dimension],
                            ordinal, extent) ||
        first > (UINT64_MAX - ordinal) / extent) {
      setError(state, "VPI array start index is out of range", argumentError);
      return false;
    }
    first = first * extent + ordinal;
  }
  if (first >= elementCount ||
      static_cast<uint64_t>(num) > elementCount - first) {
    setError(state, "VPI array section exceeds the declared range",
             argumentError);
    return false;
  }

  TALOS_RT_TRY {
    if (!prepareArrayElement(source, accessKind, rootType, baseSteps,
                             dimensions, first, section.first, section.info)) {
      setError(state, "VPI array element metadata is unavailable", vpiInternal);
      return false;
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI array element", vpiSystem);
    return false;
  }
  return true;
}

static bool arrayValueGroups(PLI_UINT32 format, uint64_t width,
                             size_t &groups) {
  groups = 1;
  if (format == vpiVectorVal)
    return checkedWordCount(width, 32, groups);
  if (format != vpiRawTwoStateVal && format != vpiRawFourStateVal)
    return true;
  if (!checkedWordCount(width, 8, groups))
    return false;
  if (format == vpiRawTwoStateVal)
    return true;
  return checkedArrayProduct(groups, 2, groups);
}

extern "C" TALOS_VPI_EXPORT void
vpi_get_value_array(vpiHandle opaque, p_vpi_arrayvalue destination,
                    PLI_INT32 *indices, PLI_UINT32 num) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return;
  if (!destination) {
    setError(state, "VPI array-value destination is null");
    return;
  }
  void *const callerBuffer = arrayValueCallerBuffer(destination);
  clearArrayValuePointer(destination);
  __vpiHandle *source = findHandle(opaque);
  if (!source)
    return;
  if (!allowProtectedSource(source, "vpi_get_value_array") ||
      rejectUnavailableVariableValue(source))
    return;
  if ((destination->flags & ~vpiUserAllocFlag) != 0) {
    failArrayValueQuery(state, destination,
                        "VPI array query has invalid allocation flags");
    return;
  }
  const bool userAllocated = (destination->flags & vpiUserAllocFlag) != 0;

  VPIArraySection section;
  if (!resolveVPIArraySection(source, indices, num, section, vpiNotice))
    return;
  auto &firstElement = section.first;
  const auto &firstInfo = section.info;
  const uint64_t elementStride = section.stride;
  const uint32_t elementVPIType = firstElement.exactVpiType;
  if (!talos::reflection::acceptsVPIArrayValueFormat(destination->format,
                                                     elementVPIType)) {
    failArrayValueQuery(
        state, destination,
        "VPI array value format does not match its element type", vpiNotice);
    return;
  }
  if (userAllocated && !callerBuffer) {
    failArrayValueQuery(state, destination,
                        "VPI array query user buffer is null");
    return;
  }
  const bool signedElement = valueSigned(&firstElement, firstInfo);

  size_t groups = 0;
  size_t outputCount = 0;
  if (!arrayValueGroups(destination->format, firstInfo.bit_width, groups) ||
      !checkedArrayProduct(groups, static_cast<size_t>(num), outputCount)) {
    failArrayValueQuery(state, destination,
                        "VPI array result exceeds host capacity", vpiSystem);
    return;
  }

  TALOS_RT_TRY {
    switch (destination->format) {
    case vpiIntVal:
      if (!userAllocated) {
        state->arrayIntegerScratch.resize(outputCount);
        destination->value.integers = state->arrayIntegerScratch.data();
      } else
        destination->value.integers = static_cast<PLI_INT32 *>(callerBuffer);
      break;
    case vpiShortIntVal:
      if (!userAllocated) {
        state->arrayShortIntScratch.resize(outputCount);
        destination->value.shortints = state->arrayShortIntScratch.data();
      } else
        destination->value.shortints = static_cast<PLI_INT16 *>(callerBuffer);
      break;
    case vpiLongIntVal:
      if (!userAllocated) {
        state->arrayLongIntScratch.resize(outputCount);
        destination->value.longints = state->arrayLongIntScratch.data();
      } else
        destination->value.longints = static_cast<PLI_INT64 *>(callerBuffer);
      break;
    case vpiRawTwoStateVal:
    case vpiRawFourStateVal:
      if (!userAllocated) {
        state->arrayRawScratch.resize(outputCount);
        destination->value.rawvals = state->arrayRawScratch.data();
      } else
        destination->value.rawvals = static_cast<PLI_BYTE8 *>(callerBuffer);
      break;
    case vpiVectorVal:
      if (!userAllocated) {
        state->arrayVectorScratch.resize(outputCount);
        destination->value.vectors = state->arrayVectorScratch.data();
      } else
        destination->value.vectors = static_cast<s_vpi_vecval *>(callerBuffer);
      break;
    case vpiTimeVal:
      if (!userAllocated) {
        state->arrayTimeScratch.resize(outputCount);
        destination->value.times = state->arrayTimeScratch.data();
      } else
        destination->value.times = static_cast<s_vpi_time *>(callerBuffer);
      break;
    case vpiRealVal:
      if (!userAllocated) {
        state->arrayRealScratch.resize(outputCount);
        destination->value.reals = state->arrayRealScratch.data();
      } else
        destination->value.reals = static_cast<double *>(callerBuffer);
      break;
    case vpiShortRealVal:
      if (!userAllocated) {
        state->arrayShortRealScratch.resize(outputCount);
        destination->value.shortreals = state->arrayShortRealScratch.data();
      } else
        destination->value.shortreals = static_cast<float *>(callerBuffer);
      break;
    default:
      failArrayValueQuery(state, destination,
                          "unsupported VPI array value format", vpiNotice);
      return;
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    failArrayValueQuery(state, destination, "VPI array result is out of memory",
                        vpiSystem);
    return;
  }
  TALOS_RT_CATCH_ALL {
    failArrayValueQuery(state, destination,
                        "could not allocate VPI array result", vpiInternal);
    return;
  }

  if (!elementStride || firstInfo.bit_width > elementStride ||
      static_cast<uint64_t>(num - 1) >
          (UINT64_MAX - firstInfo.bit_width) / elementStride) {
    failArrayValueQuery(state, destination, "VPI array read width overflows",
                        vpiSystem);
    return;
  }
  const uint64_t readWidth =
      elementStride * static_cast<uint64_t>(num - 1) + firstInfo.bit_width;
  if (firstElement.selectionBitOffset >
      UINT64_MAX - elementStride * static_cast<uint64_t>(num - 1)) {
    failArrayValueQuery(state, destination, "VPI array read offset overflows",
                        vpiSystem);
    return;
  }
  size_t readWords = 0;
  if (!checkedWordCount(readWidth, 64, readWords)) {
    failArrayValueQuery(state, destination,
                        "VPI array read exceeds host capacity", vpiSystem);
    return;
  }
  std::vector<uint64_t> &value = state->readValueScratch;
  std::vector<uint64_t> &unknown = state->readUnknownScratch;
  TALOS_RT_TRY {
    value.assign(readWords, 0);
    unknown.assign(readWords, 0);
  }
  TALOS_RT_CATCH_ALL {
    failArrayValueQuery(state, destination,
                        "VPI array read buffer is out of memory", vpiSystem);
    return;
  }
  if (talos_rt_read_design_slice(state->context, source->cursor,
                                 firstElement.selectionBitOffset, readWidth,
                                 value.data(), unknown.data()) != TALOS_RT_OK) {
    clearArrayValuePointer(destination);
    setReadError(state, source->cursor, "VPI array design read failed");
    return;
  }

  const size_t bytesPerElement =
      destination->format == vpiRawFourStateVal ? groups / 2 : groups;
  for (size_t element = 0; element != static_cast<size_t>(num); ++element) {
    const uint64_t firstBit = static_cast<uint64_t>(element) * elementStride;
    const size_t output = element * groups;
    auto valueBit = [&](uint64_t bit) {
      return logicBit(value, firstBit + bit);
    };
    auto unknownBit = [&](uint64_t bit) {
      return logicBit(unknown, firstBit + bit);
    };
    uint64_t low = 0;
    const unsigned lowBits = static_cast<unsigned>(
        std::min<uint64_t>(firstInfo.bit_width, uint64_t{64}));
    for (unsigned bit = 0; bit != lowBits; ++bit)
      if (valueBit(bit) && !unknownBit(bit))
        low |= uint64_t{1} << bit;
    if (signedElement)
      low = signExtendArrayElement(low, firstInfo.bit_width);
    switch (destination->format) {
    case vpiIntVal:
      destination->value.integers[element] = static_cast<PLI_INT32>(low);
      break;
    case vpiShortIntVal:
      destination->value.shortints[element] = static_cast<PLI_INT16>(low);
      break;
    case vpiLongIntVal:
      destination->value.longints[element] = static_cast<PLI_INT64>(low);
      break;
    case vpiTimeVal:
      destination->value.times[element] = {vpiSimTime,
                                           static_cast<PLI_UINT32>(low >> 32),
                                           static_cast<PLI_UINT32>(low), 0.0};
      break;
    case vpiRealVal:
    case vpiShortRealVal: {
      double real = 0;
      if (!decodeRealBits(&firstElement, elementVPIType, firstInfo.bit_width,
                          low, real)) {
        destination->value.rawvals = nullptr;
        return;
      }
      if (destination->format == vpiRealVal)
        destination->value.reals[element] = real;
      else
        destination->value.shortreals[element] = static_cast<float>(real);
      break;
    }
    case vpiVectorVal:
      for (size_t word = 0; word != groups; ++word) {
        uint32_t a = 0, b = 0;
        for (unsigned bit = 0; bit != 32; ++bit) {
          const uint64_t absolute = uint64_t{word} * 32 + bit;
          if (absolute >= firstInfo.bit_width)
            break;
          const bool v = valueBit(absolute);
          const bool u = unknownBit(absolute);
          a |= static_cast<uint32_t>(v != u) << bit;
          b |= static_cast<uint32_t>(u) << bit;
        }
        destination->value.vectors[output + word] = {a, b};
      }
      break;
    case vpiRawTwoStateVal:
    case vpiRawFourStateVal:
      for (size_t byte = 0; byte != bytesPerElement; ++byte) {
        uint8_t a = 0, b = 0;
        for (unsigned bit = 0; bit != 8; ++bit) {
          const uint64_t absolute = uint64_t{byte} * 8 + bit;
          if (absolute >= firstInfo.bit_width)
            break;
          const bool v = valueBit(absolute);
          const bool u = unknownBit(absolute);
          a |= static_cast<uint8_t>(v != u) << bit;
          b |= static_cast<uint8_t>(u) << bit;
        }
        destination->value.rawvals[output + byte] = a;
        if (destination->format == vpiRawFourStateVal)
          destination->value.rawvals[output + bytesPerElement + byte] = b;
      }
      break;
    default:
      break;
    }
  }
}

static bool acceptsArrayPutFormat(PLI_UINT32 format, PLI_INT32 type) {
  // The two specialized integer input layouts have different accepted
  // element types from array reads (lrm-2023.txt:73806–73811).
  switch (format) {
  case vpiShortIntVal:
    return type == vpiShortIntVar || type == vpiIntVar || type == vpiLongIntVar;
  case vpiLongIntVal:
    return type == vpiLongIntVar;
  default:
    return talos::reflection::acceptsVPIArrayValueFormat(format, type);
  }
}

static bool decodeArrayPutElement(VPIArraySection &section,
                                  const s_vpi_arrayvalue &input, size_t index,
                                  size_t groups, bool fourState,
                                  std::vector<uint64_t> &value,
                                  std::vector<uint64_t> &unknown) {
  const uint64_t width = section.info.bit_width;
  const PLI_INT32 type = section.first.exactVpiType;
  s_vpi_value scalar{};
  switch (input.format) {
  case vpiIntVal:
    scalar.format = vpiIntVal;
    scalar.value.integer = input.value.integers[index];
    break;
  case vpiShortIntVal:
    scalar.format = vpiIntVal;
    scalar.value.integer = input.value.shortints[index];
    break;
  case vpiLongIntVal:
    value[0] = static_cast<uint64_t>(input.value.longints[index]);
    return true;
  case vpiRealVal:
    scalar.format = vpiRealVal;
    scalar.value.real = input.value.reals[index];
    break;
  case vpiShortRealVal:
    scalar.format = vpiRealVal;
    scalar.value.real = input.value.shortreals[index];
    break;
  case vpiTimeVal:
    scalar.format = vpiTimeVal;
    scalar.value.time = &input.value.times[index];
    break;
  case vpiVectorVal:
    scalar.format = vpiVectorVal;
    scalar.value.vector = &input.value.vectors[index * groups];
    break;
  case vpiRawTwoStateVal:
  case vpiRawFourStateVal: {
    std::fill(value.begin(), value.end(), 0);
    std::fill(unknown.begin(), unknown.end(), 0);
    const bool rawFour = input.format == vpiRawFourStateVal;
    const size_t bytesPerPlane = rawFour ? groups / 2 : groups;
    const PLI_BYTE8 *aval = input.value.rawvals + index * groups;
    const PLI_BYTE8 *bval =
        rawFour && fourState ? aval + bytesPerPlane : nullptr;
    // Raw A and B groups are little-endian. Ignore the B group on a
    // two-state target (lrm-2023.txt:73783–73805,73845–73851).
    for (size_t byte = 0; byte < bytesPerPlane; ++byte) {
      const uint64_t a = static_cast<uint8_t>(aval[byte]);
      const uint64_t b = bval ? static_cast<uint8_t>(bval[byte]) : 0;
      const unsigned shift = (byte % 8) * 8;
      value[byte / 8] |= (a ^ b) << shift;
      unknown[byte / 8] |= b << shift;
    }
    maskValueWidth(value, width);
    maskValueWidth(unknown, width);
    return true;
  }
  default:
    setError(section.first.owner, "unsupported VPI array value format");
    return false;
  }
  if (!decodeValue(&section.first, &scalar, width, type, value, unknown))
    return false;
  if (!fourState)
    for (size_t limb = 0; limb < value.size(); ++limb) {
      value[limb] &= ~unknown[limb];
      unknown[limb] = 0;
    }
  return true;
}

extern "C" TALOS_VPI_EXPORT void vpi_put_value_array(vpiHandle opaque,
                                                     p_vpi_arrayvalue input,
                                                     PLI_INT32 *indices,
                                                     PLI_UINT32 num) {
  VPICallScope vpiCallScope;
  if (rejectCompiletfMutation(
          currentState(),
          "vpi_put_value_array is not available during compiletf"))
    return;
  __vpiHandle *array = validate(opaque);
  if (!array)
    return;
  VPIState *state = array->owner;
  talos_rt_context *context = state->context;
  if (!context->execution ||
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_WRITE) == 0) {
    setError(state, "VPI mutation requires --vpi=full");
    return;
  }
  if (state->activeTimeReason == cbReadOnlySynch) {
    setError(state, "VPI writes are forbidden in the Postponed region");
    return;
  }
  if (!allowProtectedSource(array, "vpi_put_value_array") ||
      rejectUnavailableVariableValue(array))
    return;
  if (!input) {
    setError(state, "VPI array put has no value structure");
    return;
  }
  // The flags select only immediate puts, optional notification suppression,
  // and reuse of a single element (lrm-2023.txt:73865–73878).
  constexpr PLI_UINT32 validFlags = vpiNoDelay | vpiOneValue | vpiPropagateOff;
  if ((input->flags & ~validFlags) != 0) {
    setError(state, "VPI array put has invalid flags");
    return;
  }
  const PLI_INT32 kind = vpiTypeForHandle(array);
  if ((kind != vpiRegArray && kind != vpiNetArray) || array->dynamicObject ||
      array->frameActivation) {
    setError(state, "VPI array put requires a static unpacked variable or net");
    return;
  }
  VPIArraySection section;
  if (!resolveVPIArraySection(array, indices, num, section, vpiError))
    return;
  if (!acceptsArrayPutFormat(input->format, section.first.exactVpiType)) {
    setError(state, "VPI array put format does not match its element type");
    return;
  }
  if (!arrayValueCallerBuffer(input)) {
    setError(state, "VPI array put value buffer is null");
    return;
  }

  talos_rt_design_info_v1 root{};
  if (talos_rt_cached_design_info(context, array->cursor, &root) !=
          TALOS_RT_OK ||
      (root.kind != TALOS_RT_DESIGN_RECORD_NET &&
       root.kind != TALOS_RT_DESIGN_RECORD_STORAGE) ||
      selectsTaggedUnionMember(array)) {
    setError(state, "VPI array put has no writable design storage");
    return;
  }
  if ((root.capabilities & TALOS_RT_DESIGN_CAP_WRITE) == 0) {
    reportWriteFailure(state, root, TALOS_RT_PERMISSION_DENIED);
    return;
  }
  VPIFixedPropertyValue netType{};
  if (root.kind == TALOS_RT_DESIGN_RECORD_NET &&
      talos_rt_cached_vpi_fixed_property(context, array->cursor, vpiNetType,
                                         &netType) == TALOS_RT_OK &&
      netType.payload == vpiNettypeNet) {
    setError(state, "VPI cannot write a select of a user-defined net");
    return;
  }
  const uint64_t width = section.info.bit_width;
  uint64_t offset = section.first.selectionBitOffset;
  if (width == 0 || width > section.stride || offset > root.bit_width ||
      width > root.bit_width - offset ||
      num - 1 > (root.bit_width - offset - width) / section.stride) {
    setError(state, "VPI array put has an invalid storage range", vpiInternal);
    return;
  }
  talos_rt_design_type_info_v1 shape{};
  if (talos_rt_cached_design_type_info(context, {section.info.type_offset},
                                       &shape) != TALOS_RT_OK) {
    setError(state, "VPI array put has no element type metadata", vpiInternal);
    return;
  }
  const bool fourState = !context->twoState() &&
                         (shape.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
  const bool oneValue = (input->flags & vpiOneValue) != 0;
  const size_t inputElements = oneValue ? 1 : num;
  size_t groups = 0, inputCount = 0, limbs = 0, decodedLimbs = 0;
  if (!arrayValueGroups(input->format, width, groups) ||
      !checkedArrayProduct(groups, inputElements, inputCount) ||
      !checkedWordCount(width, 64, limbs) ||
      !checkedArrayProduct(limbs, inputElements, decodedLimbs)) {
    setError(state, "VPI array put exceeds host capacity", vpiSystem);
    return;
  }
  if (input->format == vpiTimeVal)
    for (size_t index = 0; index < inputElements; ++index)
      if (input->value.times[index].type != vpiSimTime) {
        setError(state, "vpiTimeVal write requires vpiSimTime");
        return;
      }
  const DesignWritePropagation propagation =
      (input->flags & vpiPropagateOff) != 0 ? DesignWritePropagation::Suppress
                                            : DesignWritePropagation::Notify;
  TALOS_RT_TRY {
    // Decode before publishing any part of the section. In particular, a
    // malformed value for a later element must not write the earlier ones.
    std::vector<uint64_t> value(limbs), unknown(limbs);
    std::vector<uint64_t> decodedValues(decodedLimbs);
    std::vector<uint64_t> decodedUnknowns(decodedLimbs);
    for (size_t index = 0; index < inputElements; ++index) {
      if (!decodeArrayPutElement(section, *input, index, groups, fourState,
                                 value, unknown))
        return;
      std::copy(value.begin(), value.end(),
                decodedValues.data() + index * limbs);
      std::copy(unknown.begin(), unknown.end(),
                decodedUnknowns.data() + index * limbs);
    }

    ContextTransaction transaction(context);
    WakeupCheckSilentWrite silent(
        context, propagation == DesignWritePropagation::Suppress);
    bool connected = false;
    uint64_t stateOffset = 0;
    if (root.kind == TALOS_RT_DESIGN_RECORD_NET) {
      talos_rt_status status =
          talos_rt_design_state_offset(context, array->cursor, 0, &stateOffset);
      if (status == TALOS_RT_OK)
        status = talos_rt_design_net_is_connected(
            context, stateOffset, stateOffset + root.bit_width, &connected);
      if (status == TALOS_RT_OK && connected)
        status = talos_rt_validate_net_array_deposit(
            context, stateOffset + offset, section.stride, width, num);
      if (status != TALOS_RT_OK) {
        reportWriteFailure(state, root, status);
        return;
      }
    }

    if (connected) {
      for (size_t index = 0; index < num; ++index, offset += section.stride) {
        const size_t source = oneValue ? 0 : index * limbs;
        if (!writeSelection(state, array->cursor, offset,
                            decodedValues.data() + source,
                            decodedUnknowns.data() + source, width, propagation,
                            VPINetWord{offset, width}))
          return;
      }
      return;
    }

    // Plain storage needs just one publication. Preserve any padding between
    // elements as well as the values outside the section.
    const uint64_t sectionWidth = (num - 1) * section.stride + width;
    size_t sectionLimbs = 0;
    if (!checkedWordCount(sectionWidth, 64, sectionLimbs)) {
      setError(state, "VPI array put exceeds host capacity", vpiSystem);
      return;
    }
    value.assign(sectionLimbs, 0);
    unknown.assign(sectionLimbs, 0);
    if (section.stride != width &&
        talos_rt_read_design_slice(context, array->cursor, offset, sectionWidth,
                                   value.data(),
                                   unknown.data()) != TALOS_RT_OK) {
      setError(state, "VPI array put could not read its storage padding");
      return;
    }
    for (size_t index = 0; index < num; ++index) {
      const size_t source = oneValue ? 0 : index * limbs;
      const uint64_t bit = index * section.stride;
      depositBits(value, bit, decodedValues.data() + source, width);
      depositBits(unknown, bit, decodedUnknowns.data() + source, width);
    }
    if (!writeSelection(state, array->cursor, offset, value.data(),
                        unknown.data(), sectionWidth, propagation))
      return;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI array write buffer", vpiSystem);
  }
}
