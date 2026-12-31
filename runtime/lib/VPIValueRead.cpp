//===- VPIValueRead.cpp - Reading object values ---------------------------===//
//
// Reading object values (frames, class members, expressions, selections,
// nets), formatting, and vpi_get_value.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "ProcessShared.h"
#include "VPIHandleToken.h"
#include "talos/Runtime/StableHandle.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

using namespace talos::runtime::vpi;

bool vpi::decodeRealBits(__vpiHandle *handle, PLI_INT32 type, uint64_t width,
                         uint64_t bits, double &result) {
  bool shortReal = isShortRealVPIType(type);
  bool real = type == vpiRealVar || type == vpiRealNet;
  if (!shortReal && !real) {
    talos_rt_design_cursor_v1 cursor{};
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (semanticCursorFor(handle, cursor) &&
        talos_rt_cached_design_semantic_type_info(
            handle->owner->context, cursor, &semantic) == TALOS_RT_OK) {
      shortReal = semantic.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL;
      real = semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
             semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME;
    }
  }
  if (shortReal) {
    if (width != 32) {
      setError(handle->owner, "shortreal VPI object does not have 32 bits",
               vpiInternal);
      return false;
    }
    uint32_t shortBits = static_cast<uint32_t>(bits);
    float value = 0;
    std::memcpy(&value, &shortBits, sizeof(value));
    result = value;
    return true;
  }
  if (real) {
    if (width != 64) {
      setError(handle->owner, "real VPI object does not have 64 bits",
               vpiInternal);
      return false;
    }
    std::memcpy(&result, &bits, sizeof(result));
    return true;
  }
  setError(handle->owner,
           "vpiRealVal conversion is not implemented for non-real objects",
           vpiNotice);
  return false;
}

bool vpi::encodeRealBits(__vpiHandle *handle, PLI_INT32 type, uint64_t width,
                         double source, uint64_t &result) {
  if (isShortRealVPIType(type)) {
    if (width != 32) {
      setError(handle->owner, "shortreal VPI object does not have 32 bits",
               vpiInternal);
      return false;
    }
    float value = static_cast<float>(source);
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    result = bits;
    return true;
  }
  if (type == vpiRealVar || type == vpiRealNet) {
    if (width != 64) {
      setError(handle->owner, "real VPI object does not have 64 bits",
               vpiInternal);
      return false;
    }
    std::memcpy(&result, &source, sizeof(result));
    return true;
  }
  setError(handle->owner,
           "vpiRealVal conversion is not implemented for non-real objects",
           vpiNotice);
  return false;
}

talos_rt_status vpi::readFrameReference(VPIState *state,
                                        const VPIFrameReference &reference,
                                        talos_rt_design_cursor_v1 declaration,
                                        const talos_rt_design_info_v1 &info,
                                        uint64_t firstBit, uint64_t bitWidth,
                                        uint64_t *value, uint64_t *unknown) {
  TALOS_RT_TRY {
    if (!info.bit_width || info.bit_width > UINT64_MAX - 7 ||
        firstBit > info.bit_width || bitWidth > info.bit_width - firstBit)
      return TALOS_RT_INVALID_ARGUMENT;
    auto *context = state->context;
    if (reference.kind <= 1) {
      auto status = reference.kind == 0
                        ? talos_rt_vpi_automatic_validate(
                              context, reference.payload, info.bit_width)
                        : talos_rt_vpi_state_validate(
                              context, reference.payload, info.bit_width);
      if (status != TALOS_RT_OK || !value)
        return status;
      return reference.kind == 0
                 ? talos_rt_vpi_automatic_read(
                       context, reference.payload, firstBit, bitWidth,
                       reinterpret_cast<uint8_t *>(value),
                       reinterpret_cast<uint8_t *>(unknown))
                 : talos_rt_vpi_state_read(
                       context, reference.payload, firstBit, bitWidth,
                       reinterpret_cast<uint8_t *>(value),
                       reinterpret_cast<uint8_t *>(unknown));
    }
    ManagedExecutionScope managed(context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
      return TALOS_RT_INVALID_LIFECYCLE;
    ManagedObjectLease lease;
    auto status = talos_rt_managed_object_acquire(
        managed.getLane(), reference.owner,
        reference.kind == 2 ? TALOS_RT_MANAGED_CLASS
                            : TALOS_RT_MANAGED_REFERENCE_PATH,
        &lease);
    if (status != TALOS_RT_OK ||
        talos_rt_v1_object_id(reference.owner) != reference.identity)
      return TALOS_RT_INVALID_HANDLE;
    talos_rt_design_type_info_v1 type{};
    if (talos_rt_cached_design_type_info(context, {info.type_offset}, &type) !=
        TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    bool fourState = (type.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
    uint64_t planeSize = (info.bit_width + 7) / 8;
    const uint8_t *sourceValue = nullptr, *sourceUnknown = nullptr;
    std::vector<uint8_t> copiedValue, copiedUnknown;
    if (reference.kind == 2) {
      if (reference.payload > lease.extent ||
          planeSize > (lease.extent - reference.payload) / (fourState ? 2 : 1))
        return TALOS_RT_INVALID_ARGUMENT;
      if (!value)
        return TALOS_RT_OK;
      sourceValue = lease.object + reference.payload;
      sourceUnknown = fourState ? sourceValue + planeSize : nullptr;
    } else {
      // Path access takes its own lease. The active lane and validated weak
      // identity protect this query without retaining the path afterward.
      lease = ManagedObjectLease{};
      const talos_rt_element_type_v1 *element = nullptr;
      status = talos_rt_reference_path_element(reference.owner, &element);
      talos_rt_design_cursor_v1 semantic{};
      VPIValueLayoutOwner layout;
      if (status == TALOS_RT_OK)
        status = talos_rt_cached_design_semantic_root(context, declaration,
                                                      &semantic);
      if (status == TALOS_RT_OK)
        status = talos_rt_cached_vpi_value_layout_owner(context, declaration,
                                                        &layout);
      if (status == TALOS_RT_OK)
        status =
            talos_rt_vpi_element_matches(context, layout, semantic, element);
      if (status != TALOS_RT_OK)
        return status;
      if (element->value_size < planeSize || element->value_size > SIZE_MAX)
        return TALOS_RT_LAYOUT_MISMATCH;
      planeSize = element->value_size;
      fourState = (element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
      copiedValue.resize(planeSize);
      if (fourState)
        copiedUnknown.resize(planeSize);
      uint32_t present = 0;
      status = talos_rt_v1_reference_path_load(
          reference.owner, copiedValue.data(),
          fourState ? copiedUnknown.data() : nullptr, &present);
      if (status != TALOS_RT_OK || !present)
        return status != TALOS_RT_OK ? status : TALOS_RT_INVALID_HANDLE;
      if (!value)
        return TALOS_RT_OK;
      sourceValue = copiedValue.data();
      sourceUnknown = fourState ? copiedUnknown.data() : nullptr;
    }
    for (uint64_t bit = 0; bit != bitWidth; ++bit) {
      const uint64_t source = firstBit + bit, mask = uint64_t{1} << (bit % 64);
      if ((sourceValue[source / 8] >> (source % 8)) & 1)
        value[bit / 64] |= mask;
      if (unknown && sourceUnknown &&
          ((sourceUnknown[source / 8] >> (source % 8)) & 1))
        unknown[bit / 64] |= mask;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

namespace {

talos_rt_status readFrameLocalBits(__vpiHandle *handle,
                                   talos_rt_design_cursor_v1 cursor,
                                   uint64_t firstBit, uint64_t bitWidth,
                                   uint64_t *value, uint64_t *unknown) {
  talos_rt_design_info_v1 info{};
  if (talos_rt_cached_design_info(handle->owner->context, cursor, &info) !=
          TALOS_RT_OK ||
      !(info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL))
    return TALOS_RT_EOF;
  auto frame = handle->owner->frames.find(handle->frameActivation);
  if (!handle->localDeclarationID || frame == handle->owner->frames.end()) {
    setError(handle->owner, "automatic declaration requires a live frame",
             vpiNotice);
    return TALOS_RT_INVALID_HANDLE;
  }
  auto bound = frame->second.localReferences.find(handle->localDeclarationID);
  if (bound == frame->second.localReferences.end()) {
    setError(handle->owner,
             "automatic variable has not been bound in this activation",
             vpiNotice);
    return TALOS_RT_INVALID_HANDLE;
  }
  auto status = readFrameReference(handle->owner, bound->second, cursor, info,
                                   firstBit, bitWidth, value, unknown);
  if (status != TALOS_RT_OK)
    setError(handle->owner, "automatic variable storage is no longer available",
             vpiNotice);
  return status;
}

} // namespace

talos_rt_status vpi::readClassMemberBits(__vpiHandle *handle,
                                         talos_rt_design_cursor_v1 cursor,
                                         uint64_t firstBit, uint64_t bitWidth,
                                         uint64_t *value, uint64_t *unknown) {
  auto localStatus =
      readFrameLocalBits(handle, cursor, firstBit, bitWidth, value, unknown);
  if (localStatus != TALOS_RT_EOF)
    return localStatus;
  VPIClassMemberBinding member{};
  talos_rt_status status =
      talos_rt_cached_vpi_class_member(handle->owner->context, cursor, &member);
  if (status != TALOS_RT_OK)
    return status;
  if (member.isMethod || handle->classDefinitionOrigin ||
      (!member.isStatic && !handle->dynamicObject)) {
    setError(handle->owner, "class member has no readable actual", vpiNotice);
    return TALOS_RT_INVALID_HANDLE;
  }
  if (member.isStatic)
    return member.backingStorage.offset
               ? talos_rt_read_design_slice(handle->owner->context,
                                            member.backingStorage, firstBit,
                                            bitWidth, value, unknown)
               : TALOS_RT_INVALID_HANDLE;

  ManagedExecutionScope managed(handle->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return TALOS_RT_INVALID_LIFECYCLE;
  ManagedObjectLease lease;
  if (talos_rt_managed_object_acquire(managed.getLane(), handle->dynamicObject,
                                      TALOS_RT_MANAGED_CLASS,
                                      &lease) != TALOS_RT_OK ||
      talos_rt_v1_object_id(handle->dynamicObject) != handle->dynamicIdentity)
    return TALOS_RT_INVALID_HANDLE;
  const auto *descriptor =
      talos_rt_managed_object_class_descriptor(handle->dynamicObject);
  while (descriptor && descriptor->class_id != member.classID)
    descriptor = descriptor->base;
  if (!descriptor)
    return TALOS_RT_INVALID_HANDLE;

  talos_rt_design_info_v1 root{};
  talos_rt_design_type_info_v1 type{};
  if (talos_rt_cached_design_info(handle->owner->context, cursor, &root) !=
          TALOS_RT_OK ||
      talos_rt_cached_design_type_info(
          handle->owner->context, {root.type_offset}, &type) != TALOS_RT_OK ||
      firstBit > root.bit_width || bitWidth > root.bit_width - firstBit)
    return TALOS_RT_INVALID_DESIGN;
  const uint64_t planeSize = root.bit_width / 8 + (root.bit_width % 8 != 0);
  const bool fourState = (type.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
  if (member.byteOffset > lease.extent ||
      planeSize > (lease.extent - member.byteOffset) / (fourState ? 2 : 1))
    return TALOS_RT_INVALID_DESIGN;
  const uint8_t *bytes = lease.object + member.byteOffset;
  for (uint64_t bit = 0; bit != bitWidth; ++bit) {
    uint64_t sourceBit = firstBit + bit;
    uint64_t mask = uint64_t{1} << (bit % 64);
    if ((bytes[sourceBit / 8] >> (sourceBit % 8)) & 1)
      value[bit / 64] |= mask;
    if (fourState && unknown &&
        ((bytes[planeSize + sourceBit / 8] >> (sourceBit % 8)) & 1))
      unknown[bit / 64] |= mask;
  }
  return TALOS_RT_OK;
}

// Every tag and selected value comes from one coherent copy of the storage
// segment. A managed-array hop starts a new segment, copied by the existing
// container snapshot helper; later offsets are relative to that copy.
talos_rt_status vpi::readTaggedSelection(
    __vpiHandle *source, const std::vector<VPISelectionStep> &steps,
    uint64_t firstBit, uint64_t bitWidth, uint64_t *value, uint64_t *unknown) {
  if (steps.empty())
    return TALOS_RT_EOF;
  TALOS_RT_TRY {
    struct Tag {
      uint64_t offset, width, expected;
    };
    struct Segment {
      std::vector<Tag> tags;
      uint64_t offset = 0, width = 0;
      const VPISelectionStep *transition = nullptr;
      talos_rt_design_cursor_v1 semantic{};
    };
    talos_rt_design_info_v1 root{};
    talos_rt_design_cursor_v1 semantic{};
    if (talos_rt_cached_design_info(source->owner->context, source->cursor,
                                    &root) != TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    const auto semanticStatus = talos_rt_cached_design_semantic_root(
        source->owner->context, source->cursor, &semantic);
    if (semanticStatus != TALOS_RT_OK && semanticStatus != TALOS_RT_EOF)
      return TALOS_RT_INVALID_DESIGN;
    talos_rt_design_cursor_v1 physical{root.type_offset};
    uint64_t offset = 0;
    bool hasTag = false;
    std::vector<Segment> segments(1);
    for (const auto &step : steps) {
      if (step.memberSelection) {
        talos_rt_design_type_info_v1 parent{};
        if (talos_rt_cached_design_type_info(source->owner->context, physical,
                                             &parent) != TALOS_RT_OK)
          return TALOS_RT_INVALID_DESIGN;
        if (parent.kind == TALOS_RT_DESIGN_TYPE_UNION &&
            (parent.flags & TALOS_RT_DESIGN_TYPE_TAGGED)) {
          if (!parent.tag_bits || parent.tag_bits > 64 ||
              parent.tag_bits > parent.bit_width ||
              parent.bit_width > UINT64_MAX - offset || step.index < 0)
            return TALOS_RT_INVALID_DESIGN;
          hasTag = true;
          const bool packed = parent.flags & TALOS_RT_DESIGN_TYPE_PACKED;
          segments.back().tags.push_back(
              {offset + parent.bit_width - parent.tag_bits, parent.tag_bits,
               static_cast<uint64_t>(step.index) + (packed ? 0 : 1)});
        }
      }
      if (step.managedContainer) {
        segments.back().offset = offset;
        segments.back().width = 64;
        segments.back().transition = &step;
        segments.back().semantic = semantic;
        segments.emplace_back();
      }
      offset = step.bitOffset;
      physical = step.physicalType;
      semantic = step.semanticType;
    }
    if (!hasTag)
      return TALOS_RT_EOF;
    segments.back().offset = firstBit;
    segments.back().width = bitWidth;
    ManagedExecutionScope managed(source->owner->context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
      return TALOS_RT_INVALID_LIFECYCLE;
    std::vector<uint64_t> rootValue, rootUnknown;
    std::vector<uint8_t> payload;
    const talos_rt_element_type_v1 *element = nullptr;
    for (size_t index = 0; index != segments.size(); ++index) {
      const auto &segment = segments[index];
      if (!segment.width || segment.width > UINT64_MAX - segment.offset)
        return TALOS_RT_INVALID_DESIGN;
      uint64_t start = segment.offset, end = start + segment.width;
      for (const auto &tag : segment.tags) {
        start = std::min(start, tag.offset);
        end = std::max(end, tag.offset + tag.width);
      }
      if (!index) {
        size_t count = 0;
        if (!checkedWordCount(end - start, 64, count))
          return TALOS_RT_OUT_OF_RESOURCES;
        rootValue.assign(count, 0);
        rootUnknown.assign(count, 0);
        auto status =
            readClassMemberBits(source, source->cursor, start, end - start,
                                rootValue.data(), rootUnknown.data());
        if (status == TALOS_RT_EOF)
          status = talos_rt_read_design_slice(
              source->owner->context, source->cursor, start, end - start,
              rootValue.data(), rootUnknown.data());
        if (status != TALOS_RT_OK)
          return status;
      } else if (!element || !element->value_size ||
                 end / 8 + (end % 8 != 0) > element->value_size ||
                 element->value_size >
                     payload.size() /
                         ((element->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2
                                                                         : 1)) {
        return TALOS_RT_INVALID_DESIGN;
      }
      auto bit = [&](uint64_t at, bool unknownPlane) {
        if (!index) {
          const auto &plane = unknownPlane ? rootUnknown : rootValue;
          at -= start;
          return (plane[at / 64] >> (at % 64)) & 1;
        }
        if (unknownPlane && !(element->flags & TALOS_RT_ELEMENT_FOUR_STATE))
          return uint64_t{0};
        uint64_t byte = at / 8 + (unknownPlane ? element->value_size : 0);
        return uint64_t{(payload[byte] >> (at % 8)) & 1u};
      };
      for (const auto &tag : segment.tags) {
        uint64_t actual = 0, unknownTag = 0;
        for (uint64_t i = 0; i != tag.width; ++i) {
          actual |= bit(tag.offset + i, false) << i;
          unknownTag |= bit(tag.offset + i, true) << i;
        }
        if (unknownTag || actual != tag.expected) {
          setError(source->owner, "tagged union member is not currently active",
                   vpiNotice);
          return TALOS_RT_INVALID_ARGUMENT;
        }
      }
      if (!segment.transition) {
        for (uint64_t i = 0; i != bitWidth; ++i) {
          value[i / 64] |= bit(firstBit + i, false) << (i % 64);
          if (unknown)
            unknown[i / 64] |= bit(firstBit + i, true) << (i % 64);
        }
        return TALOS_RT_OK;
      }
      uint64_t word = 0, unknownWord = 0;
      for (uint64_t i = 0; i != 64; ++i) {
        word |= bit(segment.offset + i, false) << i;
        unknownWord |= bit(segment.offset + i, true) << i;
      }
      VPIContainerElementSnapshot selected;
      const auto &step = *segment.transition;
      bool found = !unknownWord;
      if (found && step.associativeKey)
        found = readInterfaceAssociativeElement(
            source, segment.semantic, word, *step.associativeKey,
            selected.value, &selected.element);
      else if (found)
        found = step.index >= 0 &&
                sequentialContainerElement(source, segment.semantic, word,
                                           static_cast<uint64_t>(step.index),
                                           selected);
      if (!found) {
        if (!source->owner->errorLevel)
          setError(source->owner,
                   "selected managed array element is unavailable", vpiNotice);
        return TALOS_RT_INVALID_HANDLE;
      }
      payload = std::move(selected.value);
      element = selected.element;
    }
    return TALOS_RT_INVALID_DESIGN;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not inspect tagged union selection",
             vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
}

namespace {

/// Read a variable or member selection from the current backing object. The
/// parent may be an unpacked array or queue, which has no whole-object VPI
/// value. Keep its declaration instead of evaluating it as an operand.
bool readExpressionSelection(__vpiHandle *handle,
                             talos_rt_design_cursor_v1 node,
                             const VPIExpressionInfo &expression,
                             const std::vector<std::optional<int64_t>> &indices,
                             bool fourState, std::vector<uint64_t> &value,
                             std::vector<uint64_t> &unknown) {
  __vpiHandle parent;
  parent.owner = handle->owner;
  auto *context = parent.owner->context;
  if (talos_rt_cached_vpi_expression_operand(context, node, 0, &parent.cursor,
                                             &parent.exactVpiType) !=
      TALOS_RT_OK)
    return false;
  inheritExpressionContext(parent, *handle);
  auto missingElement = [&]() {
    // IEEE 1800-2023 7.4.5: invalid array indices read the element default.
    if (fourState) {
      std::fill(unknown.begin(), unknown.end(), UINT64_MAX);
      if (unsigned tail = expression.bitWidth % 64)
        unknown.back() = (uint64_t{1} << tail) - 1;
    }
    return true;
  };
  const auto *access =
      talos::reflection::findVPIIndexedAccess(parent.exactVpiType);
  if (!access)
    return false;
  std::vector<VPISelectionStep> steps;
  if (expression.kind != vpiVarSelect) {
    if (!appendAggregateMemberSelection(&parent, access->accessKind,
                                        expression.code - 1, steps))
      return false;
  } else {
    if (indices.empty() || std::find(indices.begin(), indices.end(),
                                     std::nullopt) != indices.end())
      return missingElement();
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 type{};
    if (!semanticCursorFor(&parent, semantic) ||
        !semanticTypeInfo(&parent, semantic, type))
      return false;
    if (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
      for (const std::optional<int64_t> &index : indices) {
        uint64_t ordinal = 0, extent = 0;
        if ((!steps.empty() &&
             !semanticTypeInfo(&parent, steps.back().semanticType, type)) ||
            type.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY)
          return false;
        if (!sourceIndexOrdinal(type.range_left, type.range_right, *index,
                                ordinal, extent))
          return missingElement();
        if (!appendIndexedSelection(&parent, access->accessKind, *index, steps))
          return false;
      }
    } else {
      const std::optional<int64_t> &index = indices.front();
      if (*index < 0)
        return missingElement();
      ManagedExecutionScope managed(context);
      if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
        return false;
      uint64_t word = 0;
      if (!readManagedSelectionWord(&parent, {}, word))
        return false;
      VPIContainerElementSnapshot selected;
      if (!sequentialContainerElement(&parent, semantic, word, *index,
                                      selected))
        return parent.owner->errorLevel == 0 && missingElement();
      if (!selected.element)
        return false;
      auto element = snapshotMailboxValue(
          &parent, managed.getLane(), expression.semantic, *selected.element,
          selected.value.data(), /*variableView=*/true);
      if (!element || !element->integral ||
          element->bitWidth != expression.bitWidth)
        return false;
      value = std::move(element->value);
      unknown = std::move(element->unknown);
      return true;
    }
  }
  const auto &step = steps.back();
  if (step.bitWidth != expression.bitWidth)
    return false;
  auto status =
      readTaggedSelection(&parent, steps, step.bitOffset, step.bitWidth,
                          value.data(), unknown.data());
  if (status == TALOS_RT_EOF)
    status = readClassMemberBits(&parent, parent.cursor, step.bitOffset,
                                 step.bitWidth, value.data(), unknown.data());
  if (status == TALOS_RT_EOF)
    status =
        talos_rt_read_design_slice(context, parent.cursor, step.bitOffset,
                                   step.bitWidth, value.data(), unknown.data());
  if (status != TALOS_RT_OK && !parent.owner->errorLevel &&
      isUnstoredVariable(parent.owner, parent.cursor))
    setReadError(parent.owner, parent.cursor, nullptr);
  return status == TALOS_RT_OK;
}

bool knownExpressionInteger(__vpiHandle *handle,
                            talos_rt_design_cursor_v1 semanticCursor,
                            uint64_t width, const std::vector<uint64_t> &value,
                            const std::vector<uint64_t> &unknown,
                            int64_t &out) {
  if (!width || value.empty())
    return false;
  for (uint64_t word : unknown)
    if (word)
      return false;
  talos_rt_design_semantic_type_info_v1 semantic{};
  if (talos_rt_cached_design_semantic_type_info(
          handle->owner->context, semanticCursor, &semantic) != TALOS_RT_OK)
    return false;
  bool signedValue = (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
  bool negative =
      signedValue && ((value[(width - 1) / 64] >> ((width - 1) % 64)) & 1);
  for (uint64_t bit = 64; bit < width; ++bit)
    if (bool((value[bit / 64] >> (bit % 64)) & 1) != negative)
      return false;
  uint64_t bits = value[0];
  if (width < 64 && negative)
    bits |= UINT64_MAX << width;
  if ((bits >> 63) != uint64_t(negative))
    return false;
  out = static_cast<int64_t>(bits);
  return true;
}

// Known limitation: IEEE 1800-2023 37.3.5 requires vpi_get_value to fully
// evaluate an expression with side effects, but Talos cannot evaluate a source
// call on demand. A call has a value only when elaboration retained its
// result; otherwise reading it reports a notice instead of a value.
bool unretainedCallValue(__vpiHandle *handle) {
  const auto type = vpiTypeForHandle(handle);
  if (handle->form != VPIObjectForm::Design ||
      !talos::reflection::isVPIFunctionCall(type))
    return false;
  VPIExpressionInfo expression{};
  if (type == vpiSysFuncCall &&
      talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                     &expression) == TALOS_RT_OK &&
      talos::reflection::vpiTimeQuery(expression.kind, expression.code) !=
          talos::reflection::VPITimeQuery::None)
    return false;
  VPIFrozenValue frozen{};
  if (talos_rt_cached_vpi_frozen_value(handle->owner->context, handle->cursor,
                                       &frozen) == TALOS_RT_OK)
    return false;
  setError(handle->owner,
           "source function call has no retained invocation result", vpiNotice);
  return true;
}

} // namespace

bool vpi::readExpressionValue(__vpiHandle *handle,
                              const VPIExpressionInfo &rootInfo,
                              std::vector<uint64_t> &value,
                              std::vector<uint64_t> &unknown,
                              VPIExpressionPhase *phase) {
  if (rootInfo.sourceOnly &&
      !talos::reflection::isVPIZeroReplication(rootInfo.kind, rootInfo.code,
                                               rootInfo.sourceFlags)) {
    setError(handle->owner, "source expression has no elaborated result value",
             vpiNotice);
    return false;
  }
  struct Evaluated {
    VPIExpressionInfo info{};
    talos_rt_design_cursor_v1 semantic{};
    uint64_t width = 0;
    talos::reflection::VPIIntegralExpressionShape shape;
    std::vector<uint64_t> value, unknown;
    bool floating = false;
    bool phaseTypeChanged = false;
  };
  struct Pending {
    talos_rt_design_cursor_v1 cursor;
    VPIExpressionInfo info;
    uint32_t next = 0;
    std::vector<talos_rt_design_cursor_v1> children;
  };
  TALOS_RT_TRY {
    std::unordered_map<uint64_t, Evaluated> results;
    std::vector<Pending> pending;
    pending.push_back({handle->cursor, rootInfo, 0, {}});
    auto setShape = [&](Evaluated &result) {
      talos_rt_design_semantic_type_info_v1 semantic{};
      if (talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                    result.semantic,
                                                    &semantic) != TALOS_RT_OK)
        return false;
      result.shape = {
          result.width, bool(semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED),
          bool(semantic.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE),
          result.info.kind == vpiOperation ? result.info.code : 0};
      result.floating = semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
                        semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME;
      return true;
    };
    auto readLeaf = [&](talos_rt_design_cursor_v1 cursor, uint32_t kind) {
      __vpiHandle leaf;
      leaf.owner = handle->owner;
      leaf.cursor = cursor;
      leaf.exactVpiType = kind;
      leaf.classDefinitionOrigin = handle->classDefinitionOrigin;
      leaf.dynamicObject = handle->dynamicObject;
      leaf.dynamicIdentity = handle->dynamicIdentity;
      inheritExpressionContext(leaf, *handle);
      if (unretainedCallValue(&leaf))
        return false;
      const auto *policy = valuePolicyFor(&leaf);
      VPIValueSource source{};
      Evaluated result;
      if (!policy || !valueSourceFor(&leaf, *policy, source) ||
          !valueRequirementsSatisfied(&leaf, source, *policy) ||
          !readValue(&leaf, source, result.value, result.unknown))
        return false;
      result.width = source.info.bit_width;
      result.semantic = source.semanticCursor;
      if (!setShape(result))
        return false;
      results.emplace(cursor.offset, std::move(result));
      return true;
    };
    auto integer = [&](const Evaluated &operand, int64_t &out) {
      return knownExpressionInteger(handle, operand.semantic, operand.width,
                                    operand.value, operand.unknown, out);
    };
    while (!pending.empty()) {
      Pending &current = pending.back();
      using talos::reflection::VPITimeQuery;
      auto timeQuery =
          talos::reflection::vpiTimeQuery(current.info.kind, current.info.code);
      bool sourceCall =
          talos::reflection::isVPILexicalFunctionCall(current.info.kind);
      bool liveSelection = current.info.kind == vpiVarSelect ||
                           talos::reflection::isVPIExpressionMember(
                               current.info.kind, current.info.code);
      bool minTypMax = current.info.kind == vpiOperation &&
                       current.info.code == vpiMinTypMaxOp;
      uint32_t activeOperand =
          minTypMax
              ? talos::reflection::vpiMinTypMaxOperand(current.info.sourceFlags)
              : 0;
      uint32_t operandCount =
          sourceCall ? 0 : (minTypMax ? 1 : current.info.operandCount);
      if (current.next != operandCount) {
        talos_rt_design_cursor_v1 child{};
        uint32_t kind = 0;
        uint32_t operand = current.next;
        if (minTypMax) {
          operand = phase ? phase->operand : activeOperand;
          if (phase)
            phase->hasAlternatives = true;
        }
        ++current.next;
        if (talos_rt_cached_vpi_expression_operand(
                handle->owner->context, current.cursor, operand, &child,
                &kind) != TALOS_RT_OK)
          return false;
        current.children.push_back(child);
        if ((liveSelection && operand == 0) || results.count(child.offset))
          continue;
        VPIExpressionInfo expression{};
        if (talos_rt_cached_vpi_expression(handle->owner->context, child,
                                           &expression) == TALOS_RT_OK)
          pending.push_back({child, expression, 0, {}});
        else if (!readLeaf(child, kind))
          return false;
        continue;
      }
      if (talos::reflection::isVPIZeroReplication(
              current.info.kind, current.info.code, current.info.sourceFlags)) {
        // The retained operands have been read once. They contribute no bits.
        results.emplace(current.cursor.offset, Evaluated{});
        pending.pop_back();
        continue;
      }
      Evaluated result;
      result.info = current.info;
      result.width = current.info.bitWidth;
      result.semantic = current.info.semantic;
      if (!setShape(result))
        return false;
      auto child = [&](size_t index) -> const Evaluated & {
        return results.at(current.children[index].offset);
      };
      if (minTypMax && phase && phase->operand != activeOperand) {
        // The image retains the elaborated phase's type on the operation.
        // Keep the requested alternative's exact source width and type.
        const auto &selected = child(0);
        bool typeChanged = selected.width != result.width ||
                           selected.shape.isSigned != result.shape.isSigned ||
                           selected.shape.fourState != result.shape.fourState ||
                           selected.floating != result.floating;
        result = selected;
        result.info = current.info;
        result.shape.operation = current.info.code;
        result.phaseTypeChanged = typeChanged;
        results.emplace(current.cursor.offset, std::move(result));
        pending.pop_back();
        continue;
      }
      // The elaborated phase determined the types of surrounding operators.
      // A different operand type can change their context.
      if (phase) {
        bool changed = std::any_of(
            current.children.begin(), current.children.end(), [&](auto cursor) {
              return results.at(cursor.offset).phaseTypeChanged;
            });
        if (changed) {
          // Binary64 arithmetic still has its original context if one
          // operand remains real. The other operand is self-determined.
          bool hasRealOperand = std::any_of(
              current.children.begin(), current.children.end(),
              [&](auto cursor) { return results.at(cursor.offset).floating; });
          if (!result.floating || minTypMax || !hasRealOperand)
            return false;
        }
      }
      size_t words = 0;
      if (!checkedWordCount(result.width, 64, words))
        return false;
      result.value.assign(words, 0);
      result.unknown.assign(words, 0);
      auto copyBit = [&](const Evaluated &source, uint64_t from, uint64_t to) {
        if ((source.value[from / 64] >> (from % 64)) & 1)
          result.value[to / 64] |= UINT64_C(1) << (to % 64);
        if ((source.unknown[from / 64] >> (from % 64)) & 1)
          result.unknown[to / 64] |= UINT64_C(1) << (to % 64);
      };
      if (liveSelection) {
        std::vector<std::optional<int64_t>> knownIndices;
        if (current.info.kind == vpiVarSelect)
          for (size_t operand = 1; operand < current.children.size();
               ++operand) {
            int64_t index = 0;
            knownIndices.push_back(integer(child(operand), index)
                                       ? std::optional<int64_t>(index)
                                       : std::nullopt);
          }
        if (!readExpressionSelection(handle, current.cursor, current.info,
                                     knownIndices, result.shape.fourState,
                                     result.value, result.unknown)) {
          if (!handle->owner->errorLevel)
            setError(handle->owner, "VPI selection value is unavailable",
                     vpiNotice);
          return false;
        }
      } else if (timeQuery != VPITimeQuery::None) {
        __vpiHandle time;
        time.owner = handle->owner;
        time.cursor = current.cursor;
        time.exactVpiType = vpiSysFuncCall;
        auto scope = timeScopeFor(&time);
        int32_t precision = 0;
        if (!scope || !globalTimeExponent(time.owner, precision)) {
          if (!time.owner->errorLevel)
            setError(time.owner, "simulation time query has no time scale",
                     vpiNotice);
          return false;
        }
        uint64_t scale = 1;
        for (int32_t exponent = precision; exponent < scope->timeUnit;
             ++exponent) {
          if (scale > UINT64_MAX / 10)
            return false;
          scale *= 10;
        }
        uint64_t ticks = time.owner->context->schedulerTime;
        if (timeQuery == VPITimeQuery::Realtime) {
          double scaled = static_cast<double>(ticks) / static_cast<double>(scale);
          std::memcpy(result.value.data(), &scaled, sizeof(scaled));
        } else {
          // 20.3.1 and 20.3.2: round to the nearest local time unit without
          // overflowing during rounding, then keep the low bits for $stime.
          uint64_t rounded = ticks / scale +
                             (ticks % scale >= scale / 2 + scale % 2);
          result.value.front() = timeQuery == VPITimeQuery::Stime
                                     ? static_cast<uint32_t>(rounded)
                                     : rounded;
        }
      } else if (current.info.kind == vpiConstant || sourceCall) {
        VPIFrozenValue frozen{};
        if (talos_rt_cached_vpi_frozen_value(
                handle->owner->context, current.cursor, &frozen) != TALOS_RT_OK)
          return false;
        uint64_t bytes = (result.width + 7) / 8;
        bool floatingLiteral =
            talos::reflection::isVPIFloatingLiteral(frozen.kindAndFlags);
        for (uint64_t byte = 0; byte != bytes; ++byte) {
          result.value[byte / 8] |= uint64_t{frozen.payload[byte]}
                                    << ((byte % 8) * 8);
          if (!floatingLiteral)
            result.unknown[byte / 8] |= uint64_t{frozen.payload[bytes + byte]}
                                        << ((byte % 8) * 8);
        }
      } else if (minTypMax && result.floating) {
        // Both nodes have the exact floating type. Carry the selected bits
        // through the operation without a numeric conversion.
        result.value.front() = child(0).value.front();
      } else if (minTypMax) {
        const auto &selected = child(0);
        talos::designbytecode::Logic input{
            static_cast<uint32_t>(selected.width),
            selected.shape.fourState,
            {},
            {}};
        input.value.assign(selected.value.size(), 0);
        input.unknown.assign(selected.unknown.size(), 0);
        std::copy(selected.value.begin(), selected.value.end(),
                  input.value.begin());
        std::copy(selected.unknown.begin(), selected.unknown.end(),
                  input.unknown.begin());
        auto evaluated = talos::vpiexpression::resized(input, result.width,
                                                       selected.shape.isSigned,
                                                       result.shape.fourState);
        result.value = std::move(evaluated.value).takeVector();
        result.unknown = std::move(evaluated.unknown).takeVector();
      } else if (result.floating) {
        if (current.children.size() == 1) {
          uint64_t bits = child(0).value.front();
          result.value.front() = current.info.code == vpiMinusOp
                                     ? bits ^ (UINT64_C(1) << 63)
                                     : bits;
        } else {
          if (child(0).width > UINT32_MAX || child(1).width > UINT32_MAX)
            return false;
          // IEEE 1800-2023 6.12.1 and 11.8.2. Convert each integral operand
          // at its own width and signedness, interpreting each X/Z bit as 0.
          auto asReal = [](const Evaluated &operand) {
            if (operand.floating) {
              double real;
              std::memcpy(&real, operand.value.data(), sizeof(real));
              return real;
            }
            talos::designbytecode::Logic bits{};
            bits.width = static_cast<uint32_t>(operand.width);
            bits.value.assign(operand.value.size(), 0);
            bits.unknown.assign(operand.value.size(), 0);
            for (size_t word = 0; word != operand.value.size(); ++word)
              bits.value[word] = operand.value[word] & ~operand.unknown[word];
            return talos::designbytecode::integerToDouble(
                std::move(bits), operand.shape.isSigned);
          };
          double lhs = asReal(child(0)), rhs = asReal(child(1));
          double real;
          switch (current.info.code) {
          case vpiAddOp:
            real = lhs + rhs;
            break;
          case vpiSubOp:
            real = lhs - rhs;
            break;
          case vpiMultOp:
            real = lhs * rhs;
            break;
          case vpiDivOp:
            real = lhs / rhs;
            break;
          case vpiPowerOp:
            real = std::pow(lhs, rhs);
            break;
          default:
            return false;
          }
          std::memcpy(result.value.data(), &real, sizeof(real));
        }
      } else if (current.info.kind == vpiOperation) {
        if (current.info.code != vpiConcatOp &&
            current.info.code != vpiMultiConcatOp) {
          using talos::designbytecode::Logic;
          std::array<Logic, 3> values{};
          std::array<talos::reflection::VPIIntegralExpressionShape, 3> shapes{};
          if (current.children.size() > values.size())
            return false;
          for (size_t index = 0; index != current.children.size(); ++index) {
            const auto &input = child(index);
            shapes[index] = input.shape;
            Logic &logic = values[index];
            logic.width = static_cast<uint32_t>(input.width);
            logic.fourState = input.shape.fourState;
            logic.value.assign(input.value.size(), 0);
            logic.unknown.assign(input.unknown.size(), 0);
            std::copy(input.value.begin(), input.value.end(),
                      logic.value.begin());
            std::copy(input.unknown.begin(), input.unknown.end(),
                      logic.unknown.begin());
          }
          Logic evaluated = talos::vpiexpression::evaluate(
              current.info.code, result.shape, values, shapes);
          result.value = std::move(evaluated.value).takeVector();
          result.unknown = std::move(evaluated.unknown).takeVector();
        } else {
          bool repeat = current.info.code == vpiMultiConcatOp;
          int64_t repetitions = 1;
          if (repeat && (!integer(child(0), repetitions) || repetitions <= 0))
            return false;
          uint64_t repetitionWidth = 0;
          for (size_t index = repeat; index != current.children.size();
               ++index) {
            uint64_t width = child(index).width;
            if (width > result.width - repetitionWidth)
              return false;
            repetitionWidth += width;
          }
          if (!repetitionWidth || result.width % repetitionWidth ||
              uint64_t(repetitions) != result.width / repetitionWidth)
            return false;
          uint64_t destination = 0;
          for (int64_t repetition = 0; repetition != repetitions; ++repetition)
            for (size_t index = current.children.size();
                 index != size_t(repeat);) {
              const auto &operand = child(--index);
              for (uint64_t bit = 0; bit != operand.width; ++bit)
                copyBit(operand, bit, destination++);
            }
        }
      } else {
        const auto &parent = child(0);
        talos_rt_design_semantic_type_info_v1 semantic{};
        if (talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                      parent.semantic,
                                                      &semantic) != TALOS_RT_OK)
          return false;
        bool hasRange =
            (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
        bool ascending = hasRange && semantic.range_left < semantic.range_right;
        int64_t right = hasRange ? semantic.range_right : 0;
        bool bitSelect =
            talos::reflection::isVPIBitSelection(current.info.kind);
        int64_t base = 0, rightBound = 0;
        bool available = integer(child(1), base) &&
                         (bitSelect || integer(child(2), rightBound));
        bool indexed = current.info.kind == vpiIndexedPartSelect;
        __int128 first = indexed || bitSelect
                             ? static_cast<__int128>(base)
                             : static_cast<__int128>(rightBound);
        if (indexed && current.info.code == 1 && ascending)
          first += result.width - 1;
        if (indexed && current.info.code == 2 && !ascending)
          first -= result.width - 1;
        bool fourState =
            (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0;
        for (uint64_t bit = 0; bit != result.width; ++bit) {
          __int128 sourceIndex = ascending ? first - bit : first + bit;
          __int128 offset = ascending
                                ? static_cast<__int128>(right) - sourceIndex
                                : sourceIndex - static_cast<__int128>(right);
          if (!available || offset < 0 || offset >= parent.width) {
            if (fourState)
              result.unknown[bit / 64] |= UINT64_C(1) << (bit % 64);
          } else
            copyBit(parent, static_cast<uint64_t>(offset), bit);
        }
      }
      uint64_t cursor = current.cursor.offset;
      results.emplace(cursor, std::move(result));
      pending.pop_back();
    }
    auto result = results.find(handle->cursor.offset);
    if (result == results.end())
      return false;
    if (phase) {
      phase->semantic = result->second.semantic;
      phase->width = result->second.width;
    }
    value = std::move(result->second.value);
    unknown = std::move(result->second.unknown);
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "expression value evaluation is unavailable",
             vpiNotice);
    return false;
  }
}

bool vpi::readValue(__vpiHandle *handle, const VPIValueSource &source,
                    std::vector<uint64_t> &value,
                    std::vector<uint64_t> &unknown) {
  if (source.primitiveValue) {
    constexpr uint16_t negative = (uint16_t{1} << 7) - 1;
    constexpr uint16_t zero = uint16_t{1} << 7;
    constexpr uint16_t positive =
        ((uint16_t{1} << 15) - 1) & ~(negative | zero);
    bool hasNegative = source.primitiveStrength & negative;
    bool hasZero = source.primitiveStrength & zero;
    bool hasPositive = source.primitiveStrength & positive;
    bool z = hasZero && !hasNegative && !hasPositive;
    bool u = z || (hasNegative + hasZero + hasPositive) != 1;
    TALOS_RT_TRY {
      value.assign(1, z || (!u && hasPositive));
      unknown.assign(1, u);
      return true;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI primitive value buffer is out of memory",
               vpiSystem);
      return false;
    }
  }
  VPIExpressionInfo expression{};
  // Constant calls read their frozen result through the packed value path.
  if (source.form == VPIObjectForm::Design &&
      talos_rt_cached_vpi_expression(handle->owner->context, source.cursor,
                                     &expression) == TALOS_RT_OK &&
      (!talos::reflection::isVPILexicalFunctionCall(source.exactType) ||
       talos::reflection::vpiTimeQuery(expression.kind, expression.code) !=
           talos::reflection::VPITimeQuery::None))
    return readExpressionValue(handle, expression, value, unknown);
  if (source.form == VPIObjectForm::SnapshotValue) {
    if (!handle->snapshot->readable) {
      setError(handle->owner, "snapshot member has no readable value",
               vpiNotice);
      return false;
    }
    TALOS_RT_TRY {
      value = handle->snapshot->value;
      unknown = handle->snapshot->unknown;
      return true;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI snapshot value buffer is out of memory",
               vpiSystem);
      return false;
    }
  }
  const auto &info = source.info;
  if (info.bit_width == 0 || info.kind == TALOS_RT_DESIGN_RECORD_DRIVER) {
    setError(handle->owner,
             "VPI value access requires readable storage or net");
    return false;
  }
  size_t limbs = 0;
  if (!checkedWordCount(info.bit_width, 64, limbs)) {
    setError(handle->owner, "VPI value width exceeds host capacity", vpiSystem);
    return false;
  }
  TALOS_RT_TRY {
    value.assign(limbs, 0);
    unknown.assign(limbs, 0);
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "VPI value buffer is out of memory", vpiSystem);
    return false;
  }
  if (source.form == VPIObjectForm::IntegralConstant) {
    value[0] = static_cast<uint64_t>(handle->integralValue);
    return true;
  }
  if (source.form == VPIObjectForm::Indexed &&
      source.cursor.offset == handle->cursor.offset) {
    const auto guarded = readTaggedSelection(
        handle, handle->selectionSteps, source.selectionBitOffset,
        info.bit_width, value.data(), unknown.data());
    if (guarded != TALOS_RT_EOF) {
      if (guarded != TALOS_RT_OK && !handle->owner->errorLevel)
        setError(handle->owner, "tagged union value read failed", vpiNotice);
      return guarded == TALOS_RT_OK;
    }
  }
  if (source.form == VPIObjectForm::Design) {
    VPIFrozenValue frozen{};
    talos_rt_status frozenStatus = talos_rt_cached_vpi_frozen_value(
        handle->owner->context, source.cursor, &frozen);
    if (frozenStatus == TALOS_RT_OK) {
      bool immutableReal = frozen.kindAndFlags ==
                           uint32_t(talos::reflection::FrozenValueKind::Real);
      if ((!immutableReal &&
           (frozen.kindAndFlags & talos::reflection::frozenValueKindMask) !=
               static_cast<uint32_t>(
                   talos::reflection::FrozenValueKind::Packed)) ||
          frozen.bitWidth != info.bit_width ||
          frozen.payloadSize !=
              ((info.bit_width + 7) / 8) * (immutableReal ? 1 : 2)) {
        setError(handle->owner, "invalid immutable VPI value metadata",
                 vpiInternal);
        return false;
      }
      uint64_t planeBytes = (info.bit_width + 7) / 8;
      for (uint64_t byte = 0; byte != planeBytes; ++byte) {
        size_t word = static_cast<size_t>(byte / 8);
        unsigned shift = static_cast<unsigned>((byte % 8) * 8);
        value[word] |= uint64_t{frozen.payload[byte]} << shift;
        if (!immutableReal)
          unknown[word] |= uint64_t{frozen.payload[planeBytes + byte]} << shift;
      }
      return true;
    }
  }
  talos_rt_status memberStatus =
      readClassMemberBits(handle, source.cursor, source.selectionBitOffset,
                          info.bit_width, value.data(), unknown.data());
  if (memberStatus != TALOS_RT_EOF) {
    if (memberStatus != TALOS_RT_OK && !handle->owner->errorLevel)
      setError(handle->owner, "VPI class member read failed", vpiInternal);
    return memberStatus == TALOS_RT_OK;
  }
  if (source.form == VPIObjectForm::Indexed) {
    if (talos_rt_read_design_slice(
            handle->owner->context, source.cursor, source.selectionBitOffset,
            info.bit_width, value.data(), unknown.data()) != TALOS_RT_OK) {
      setReadError(handle->owner, source.cursor,
                   "VPI indexed design read failed");
      return false;
    }
    return true;
  }
  talos_rt_status status =
      talos_rt_v1_design_read(handle->owner->context, source.cursor,
                              value.data(), unknown.data(), info.bit_width);
  if (status != TALOS_RT_OK) {
    setReadError(handle->owner, source.cursor, "VPI design read failed");
    return false;
  }
  return true;
}

bool vpi::readManagedStateWord(__vpiHandle *handle,
                               const talos_rt_design_info_v1 &info,
                               VPIObjectForm form,
                               talos_rt_design_cursor_v1 cursor,
                               uint64_t selectionBitOffset, uint64_t &word) {
  if (form == VPIObjectForm::SnapshotValue &&
      handle->snapshot->exactType == vpiClassVar &&
      handle->snapshot->bitWidth == 64) {
    if (!handle->snapshot->readable) {
      setError(handle->owner, "snapshot member has no readable class reference",
               vpiNotice);
      return false;
    }
    if (handle->snapshot->object) {
      ManagedExecutionScope managed(handle->owner->context);
      if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
        setError(handle->owner, "snapshot query cannot enter GC scope",
                 vpiInternal);
        return false;
      }
      ManagedObjectLease lease;
      if (talos_rt_managed_object_acquire(
              managed.getLane(), handle->snapshot->object,
              TALOS_RT_MANAGED_INVALID, &lease) != TALOS_RT_OK ||
          talos_rt_v1_object_id(handle->snapshot->object) !=
              handle->snapshot->identity) {
        setError(handle->owner, "snapshot references a reclaimed class object",
                 vpiNotice);
        return false;
      }
    }
    word = handle->snapshot->value[0];
    return true;
  }
  talos_rt_design_type_info_v1 type{};
  if (info.type_offset == 0 ||
      talos_rt_cached_design_type_info(
          handle->owner->context, {info.type_offset}, &type) != TALOS_RT_OK ||
      type.kind != TALOS_RT_DESIGN_TYPE_SCALAR || type.bit_width != 64 ||
      info.bit_width != 64 ||
      (form != VPIObjectForm::Design && form != VPIObjectForm::Indexed)) {
    setError(handle->owner, "invalid managed VPI storage representation",
             vpiInternal);
    return false;
  }
  if (form == VPIObjectForm::Indexed &&
      std::any_of(
          handle->selectionSteps.begin(), handle->selectionSteps.end(),
          [](const VPISelectionStep &step) { return step.managedContainer; }))
    return readManagedSelectionWord(handle, handle->selectionSteps, word);
  uint64_t unknown = 0;
  word = 0;
  if (form == VPIObjectForm::Indexed &&
      cursor.offset == handle->cursor.offset) {
    const auto guarded =
        readTaggedSelection(handle, handle->selectionSteps, selectionBitOffset,
                            64, &word, &unknown);
    if (guarded != TALOS_RT_EOF) {
      if ((guarded != TALOS_RT_OK || unknown) && !handle->owner->errorLevel)
        setError(handle->owner, "tagged union reference read failed",
                 vpiNotice);
      return guarded == TALOS_RT_OK && !unknown;
    }
  }
  talos_rt_status status = readClassMemberBits(
      handle, cursor, selectionBitOffset, 64, &word, &unknown);
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
    return false;
  if (status == TALOS_RT_EOF)
    status = form == VPIObjectForm::Indexed
                 ? talos_rt_read_design_slice(handle->owner->context, cursor,
                                              selectionBitOffset, 64, &word,
                                              &unknown)
                 : talos_rt_v1_design_read(handle->owner->context, cursor,
                                           &word, &unknown, 64);
  if (status != TALOS_RT_OK) {
    if (isUnstoredVariable(handle->owner, cursor))
      setReadError(handle->owner, cursor, nullptr);
    else if (!handle->owner->errorLevel)
      setError(handle->owner, "managed VPI state read failed", vpiInternal);
    return false;
  }
  if (unknown != 0) {
    setError(handle->owner, "managed VPI state contains unknown bits",
             vpiInternal);
    return false;
  }
  if (type.flags != 0) {
    setError(handle->owner, "invalid managed VPI storage representation",
             vpiInternal);
    return false;
  }
  return true;
}

bool vpi::readManagedStateWord(__vpiHandle *handle, uint64_t &word) {
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return false;
  return readManagedStateWord(handle, info, handle->form, handle->cursor,
                              handle->selectionBitOffset, word);
}

// The current element count of the dynamic array, queue or associative array
// that `handle` denotes, read from the managed container its storage
// references. An array that was never allocated is empty.
bool vpi::managedContainerLength(__vpiHandle *handle, uint64_t &count) {
  talos_rt_context *context = handle->owner->context;
  ContextTransaction transaction(context);
  ManagedExecutionScope managed(context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(handle->owner, "dynamic array VPI query cannot enter GC scope",
             vpiInternal);
    return false;
  }
  uint64_t word = 0;
  if (!readManagedStateWord(handle, word))
    return false;
  count = 0;
  if (!word)
    return true;
  auto *object =
      reinterpret_cast<talos_rt_object_v1 *>(static_cast<uintptr_t>(word));
  if (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object)) != word ||
      !talos_rt_managed_object_belongs_to(context, object)) {
    setError(handle->owner, "invalid dynamic array reference", vpiInternal);
    return false;
  }
  count = talos_rt_v1_container_size(object);
  return true;
}

// IEEE 1800-2023 37.17 detail 9: the number of variables in a dynamic array,
// queue or associative array is its current element count. A multidimensional
// array with such a dimension (int q[$][2], int fa[2][]) is reported as
// unavailable.
bool vpi::managedArrayElementCount(__vpiHandle *handle,
                                   talos_rt_design_cursor_v1 semantic,
                                   uint64_t &count) {
  talos_rt_design_cursor_v1 child{};
  talos_rt_design_semantic_type_info_v1 childType{};
  if (!semanticElement(handle, semantic, child) ||
      !semanticTypeInfo(handle, child, childType))
    return false;
  if (childType.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
      isManagedArrayKind(childType.kind)) {
    setError(handle->owner,
             "vpiSize of a multidimensional array with a dynamic, queue or "
             "associative dimension is not available",
             vpiNotice);
    return false;
  }
  return managedContainerLength(handle, count);
}

bool vpi::readManagedStateWord(__vpiHandle *handle,
                               const VPIValueSource &source, uint64_t &word) {
  return readManagedStateWord(handle, source.info, source.form, source.cursor,
                              source.selectionBitOffset, word);
}

bool vpi::managedStringLength(__vpiHandle *handle,
                              const talos_rt_design_info_v1 &info,
                              VPIObjectForm form,
                              talos_rt_design_cursor_v1 cursor,
                              uint64_t selectionBitOffset, PLI_INT32 &length) {
  ContextTransaction transaction(handle->owner->context);
  ManagedExecutionScope managed(handle->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(handle->owner, "managed string VPI query cannot enter GC scope",
             vpiInternal);
    return false;
  }
  uint64_t string = 0;
  if (!readManagedStateWord(handle, info, form, cursor, selectionBitOffset,
                            string))
    return false;
  if (talos_rt_v1_gc_candidate_root(handle->owner->context, string,
                                    TALOS_RT_MANAGED_ROOT_KIND_STRING) !=
      string) {
    setError(handle->owner, "invalid managed string in VPI design state",
             vpiInternal);
    return false;
  }
  ScopedManagedWordRoot root(managed.getLane(), &string);
  if (root.getStatus() != TALOS_RT_OK ||
      talos_rt_validate_string(handle->owner->context, string) != TALOS_RT_OK) {
    setError(handle->owner, "invalid managed string in VPI design state",
             vpiInternal);
    return false;
  }
  length = static_cast<PLI_INT32>(std::min<uint64_t>(
      talos_rt_v1_string_length(static_cast<talos_rt_string_v1>(string)),
      INT32_MAX));
  return true;
}

bool vpi::valueSigned(__vpiHandle *handle,
                      const talos_rt_design_info_v1 &objectInfo, PLI_INT32 type,
                      bool hasSemanticCursor,
                      talos_rt_design_cursor_v1 semanticCursor) {
  if (type == vpiNetBit || type == vpiRegBit || type == vpiBitSelect ||
      type == vpiPartSelect || type == vpiIndexedPartSelect)
    return false;
  if (hasSemanticCursor) {
    talos_rt_design_semantic_type_info_v1 info{};
    if (talos_rt_cached_design_semantic_type_info(
            handle->owner->context, semanticCursor, &info) == TALOS_RT_OK)
      return (info.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
  }
  if (objectInfo.type_offset != 0) {
    talos_rt_design_type_info_v1 typeInfo{};
    if (talos_rt_cached_design_type_info(handle->owner->context,
                                         {objectInfo.type_offset},
                                         &typeInfo) == TALOS_RT_OK)
      return (typeInfo.flags & TALOS_RT_DESIGN_TYPE_SIGNED) != 0;
  }
  // Legacy immutable records may lack both semantic and physical type
  // metadata. The predefined integer kinds are signed unless explicitly
  // declared otherwise, which current records preserve in one of those two
  // metadata graphs.
  switch (type) {
  case vpiIntegerNet:
  case vpiByteNet:
  case vpiShortIntNet:
  case vpiIntNet:
  case vpiLongIntNet:
  case vpiIntegerVar:
  case vpiByteVar:
  case vpiShortIntVar:
  case vpiIntVar:
  case vpiLongIntVar:
    return true;
  default:
    return false;
  }
}

bool vpi::valueSigned(__vpiHandle *handle,
                      const talos_rt_design_info_v1 &objectInfo) {
  talos_rt_design_cursor_v1 semanticCursor{};
  const bool hasSemanticCursor = semanticCursorFor(handle, semanticCursor);
  return valueSigned(handle, objectInfo, vpiTypeForHandle(handle),
                     hasSemanticCursor, semanticCursor);
}

bool vpi::valueSigned(__vpiHandle *handle, const VPIValueSource &source) {
  return valueSigned(handle, source.info,
                     static_cast<PLI_INT32>(source.exactType),
                     source.hasSemanticCursor, source.semanticCursor);
}

namespace {

bool hasUnknownBits(const std::vector<uint64_t> &unknown, uint64_t width) {
  const size_t fullWords = static_cast<size_t>(width / 64);
  for (size_t word = 0; word != fullWords; ++word)
    if (unknown[word] != 0)
      return true;
  const unsigned tail = static_cast<unsigned>(width % 64);
  return tail != 0 && (unknown[fullWords] & ((uint64_t{1} << tail) - 1)) != 0;
}

} // namespace

bool vpi::formatRadixValue(std::string &result,
                           const std::vector<uint64_t> &value,
                           const std::vector<uint64_t> &unknown, uint64_t width,
                           unsigned digitBits) {
  static constexpr char digits[] = "0123456789abcdef";
  size_t count = 0;
  if (width != 0 && !checkedWordCount(width, digitBits, count))
    return false;
  result.assign(count, '0');
  for (size_t digitIndex = 0; digitIndex != count; ++digitIndex) {
    const uint64_t firstBit = uint64_t{digitIndex} * digitBits;
    const unsigned bits =
        static_cast<unsigned>(std::min<uint64_t>(digitBits, width - firstBit));
    unsigned digit = 0;
    bool anyUnknown = false;
    bool allUnknown = true;
    bool anyX = false;
    bool anyZ = false;
    for (unsigned bit = 0; bit != bits; ++bit) {
      const uint64_t absolute = firstBit + bit;
      const bool v = logicBit(value, absolute);
      const bool u = logicBit(unknown, absolute);
      if (!u) {
        allUnknown = false;
        digit |= static_cast<unsigned>(v) << bit;
      } else {
        anyUnknown = true;
        anyX |= !v;
        anyZ |= v;
      }
    }
    char rendered = digits[digit];
    if (anyUnknown) {
      if (allUnknown && anyX && !anyZ)
        rendered = 'x';
      else if (allUnknown && anyZ && !anyX)
        rendered = 'z';
      else if (anyX)
        rendered = 'X';
      else
        rendered = 'Z';
    }
    result[count - 1 - digitIndex] = rendered;
  }
  return true;
}

namespace {

void negateWidth(std::vector<uint64_t> &value, uint64_t width) {
  for (uint64_t &word : value)
    word = ~word;
  uint64_t carry = 1;
  for (uint64_t &word : value) {
    const uint64_t previous = word;
    word += carry;
    carry = carry && word < previous;
  }
  maskValueWidth(value, width);
}

} // namespace

void vpi::formatDecimalValue(std::string &result,
                             const std::vector<uint64_t> &source,
                             const std::vector<uint64_t> &unknown,
                             uint64_t width, bool isSigned) {
  if (hasUnknownBits(unknown, width)) {
    result = "x";
    return;
  }
  std::vector<uint64_t> magnitude = source;
  maskValueWidth(magnitude, width);
  const bool negative = isSigned && logicBit(magnitude, width - 1);
  if (negative)
    negateWidth(magnitude, width);
  size_t last = magnitude.size();
  while (last != 0 && magnitude[last - 1] == 0)
    --last;
  if (last == 0) {
    result = "0";
    return;
  }
  result.clear();
  while (last != 0) {
    uint64_t remainder = 0;
    for (size_t word = last; word-- != 0;) {
      const unsigned __int128 dividend =
          (static_cast<unsigned __int128>(remainder) << 64) | magnitude[word];
      magnitude[word] = static_cast<uint64_t>(dividend / 10);
      remainder = static_cast<uint64_t>(dividend % 10);
    }
    result.push_back(static_cast<char>('0' + remainder));
    while (last != 0 && magnitude[last - 1] == 0)
      --last;
  }
  if (negative)
    result.push_back('-');
  std::reverse(result.begin(), result.end());
}

long double vpi::logicToReal(const std::vector<uint64_t> &value,
                             const std::vector<uint64_t> &unknown,
                             uint64_t width, bool isSigned) {
  std::vector<uint64_t> magnitude = value;
  for (size_t word = 0; word != magnitude.size(); ++word)
    magnitude[word] &= ~unknown[word];
  const bool negative =
      isSigned && logicBit(value, width - 1) && !logicBit(unknown, width - 1);
  if (negative)
    negateWidth(magnitude, width);
  // Convert a single word directly so platforms where long double is double
  // do not round after each bit before rounding the final integer (6.12.1).
  if (width <= 64) {
    long double result = static_cast<long double>(magnitude[0]);
    return negative ? -result : result;
  }
  long double result = 0;
  for (uint64_t bit = width; bit-- != 0;)
    result = std::ldexp(result, 1) + (logicBit(magnitude, bit) ? 1 : 0);
  return negative ? -result : result;
}

// The rightmost character supplies the low eight bits (IEEE 1800-2023
// 6.16, lrm-2023.txt:6721-6727). The destination has been zero-initialized.
void vpi::packStringBits(std::string_view bytes, uint64_t width,
                         std::vector<uint64_t> &value) {
  constexpr unsigned characterBits = 8;
  const uint64_t count = std::min<uint64_t>(
      bytes.size(), width / characterBits + (width % characterBits != 0));
  for (uint64_t byte = 0; byte < count; ++byte) {
    const uint64_t bit = byte * characterBits;
    const auto character = static_cast<uint8_t>(bytes[bytes.size() - 1 - byte]);
    value[bit / 64] |= uint64_t{character} << (bit % 64);
  }
  maskValueWidth(value, width);
}

namespace {

bool packStringValue(std::string_view bytes, std::vector<uint64_t> &value,
                     std::vector<uint64_t> &unknown, uint64_t &width) {
  if (static_cast<uint64_t>(bytes.size()) > UINT64_MAX / 8)
    return false;
  width = static_cast<uint64_t>(bytes.size()) * 8;
  size_t words = 0;
  if (width != 0 && !checkedWordCount(width, 64, words))
    return false;
  value.assign(words, 0);
  unknown.assign(words, 0);
  packStringBits(bytes, width, value);
  return true;
}

PLI_INT32 strengthCode(unsigned distance) {
  static constexpr PLI_INT32 codes[] = {
      vpiHiZ,         vpiSmallCharge, vpiMediumCharge, vpiWeakDrive,
      vpiLargeCharge, vpiPullDrive,   vpiStrongDrive,  vpiSupplyDrive,
  };
  return codes[std::min<unsigned>(distance, 7)];
}

void decodeStrengthRange(uint16_t range, PLI_INT32 &strength0,
                         PLI_INT32 &strength1) {
  if (range == 0) {
    strength0 = vpiStrongDrive;
    strength1 = vpiStrongDrive;
    return;
  }
  unsigned low = 0;
  while (low != 15 && (range & (uint16_t{1} << low)) == 0)
    ++low;
  unsigned high = 15;
  while (high != low && (range & (uint16_t{1} << (high - 1))) == 0)
    --high;
  --high;
  strength0 = strengthCode(low <= 7 ? 7 - low : low - 7);
  strength1 = strengthCode(high <= 7 ? 7 - high : high - 7);
}

bool readNetStrength(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                     uint64_t bitOffset, uint16_t &range) {
  uint64_t stateOffset = 0;
  if (talos_rt_design_state_offset(handle->owner->context, cursor, bitOffset,
                                   &stateOffset) != TALOS_RT_OK) {
    setError(handle->owner, "VPI net strength offset is unavailable",
             vpiInternal);
    return false;
  }
  if (talos_rt_vpi_net_strength(handle->owner->context, stateOffset, &range) ==
      TALOS_RT_OK)
    return true;
  setError(handle->owner, "could not retrieve VPI net strength", vpiInternal);
  return false;
}

} // namespace

bool vpi::readKnownExpressionInteger(__vpiHandle *expression, int64_t &result) {
  const auto *policy = valuePolicyFor(expression);
  VPIValueSource source{};
  std::vector<uint64_t> value, unknown;
  return policy && valueSourceFor(expression, *policy, source) &&
         valueRequirementsSatisfied(expression, source, *policy) &&
         readValue(expression, source, value, unknown) &&
         knownExpressionInteger(expression, source.semanticCursor,
                                source.info.bit_width, value, unknown, result);
}

// Resolve source selections to their current underlying declaration and span.
// Strength forwarding alone may look through scalar concat/replication. Those
// Operation occurrences never become aliases for object comparison (38.3).
talos_rt_status vpi::selectedObjectSpan(__vpiHandle *handle,
                                        const VPIValueSource &initial,
                                        uint64_t width,
                                        bool forwardScalarConcat,
                                        VPISelectedSpan &span) {
  auto *context = handle->owner->context;
  __vpiHandle selected;
  selected.owner = handle->owner;
  selected.cursor = handle->cursor;
  selected.exactVpiType = handle->exactVpiType;
  selected.frameActivation = handle->frameActivation;
  selected.expressionFrameActivation = handle->expressionFrameActivation;
  selected.dynamicObject = handle->dynamicObject;
  selected.dynamicIdentity = handle->dynamicIdentity;
  VPIValueSource source = initial;
  uint64_t offset = 0;
  auto operand = [&](uint32_t index, __vpiHandle &child) {
    child.owner = handle->owner;
    child.expressionFrameActivation = handle->expressionFrameActivation;
    child.dynamicObject = handle->dynamicObject;
    child.dynamicIdentity = handle->dynamicIdentity;
    if (talos_rt_cached_vpi_expression_operand(
            context, selected.cursor, index, &child.cursor,
            &child.exactVpiType) != TALOS_RT_OK)
      return false;
    inheritExpressionContext(child, selected);
    return true;
  };
  auto integer = [&](uint32_t index, int64_t &result) {
    __vpiHandle child;
    return operand(index, child) && readKnownExpressionInteger(&child, result);
  };
  for (;;) {
    VPIExpressionInfo expression{};
    if (talos_rt_cached_vpi_expression(context, selected.cursor, &expression) !=
        TALOS_RT_OK) {
      uint64_t base =
          source.form == VPIObjectForm::Indexed ? source.selectionBitOffset : 0;
      if (!width || offset > source.info.bit_width ||
          width > source.info.bit_width - offset || offset > UINT64_MAX - base)
        return TALOS_RT_EOF;
      span = {source.cursor, source.info, source.exactType, base + offset,
              width};
      return TALOS_RT_OK;
    }
    // A one-bit concatenation can contain exactly one positive-width data
    // operand. Preserve its structural net connection, including {1{net}}.
    if (forwardScalarConcat && expression.kind == vpiOperation &&
        expression.bitWidth == 1) {
      bool concat =
          expression.code == vpiConcatOp && expression.operandCount == 1;
      int64_t repetitions = 0;
      bool repeat = expression.code == vpiMultiConcatOp &&
                    expression.operandCount == 2 && integer(0, repetitions) &&
                    repetitions == 1;
      if (concat || repeat) {
        __vpiHandle child;
        if (!operand(repeat ? 1 : 0, child))
          return TALOS_RT_INVALID_DESIGN;
        const auto *policy = valuePolicyFor(&child);
        if (!policy || !valueSourceFor(&child, *policy, source))
          return TALOS_RT_INVALID_HANDLE;
        selected.cursor = child.cursor;
        selected.exactVpiType = child.exactVpiType;
        continue;
      }
    }
    if (!talos::reflection::isVPIBitSelection(expression.kind) &&
        expression.kind != vpiPartSelect &&
        expression.kind != vpiIndexedPartSelect)
      return TALOS_RT_EOF;
    __vpiHandle parent;
    if (!operand(0, parent))
      return TALOS_RT_INVALID_DESIGN;
    const auto *policy = valuePolicyFor(&parent);
    VPIValueSource parentSource{};
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (!policy || !valueSourceFor(&parent, *policy, parentSource) ||
        talos_rt_cached_design_semantic_type_info(
            context, parentSource.semanticCursor, &semantic) != TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    bool indexed = expression.kind == vpiIndexedPartSelect;
    bool hasRange = (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
    bool ascending = hasRange && semantic.range_left < semantic.range_right;
    int64_t right = hasRange ? semantic.range_right : 0;
    int64_t bound = 0;
    if (!integer(indexed ||
                         talos::reflection::isVPIBitSelection(expression.kind)
                     ? 1
                     : 2,
                 bound))
      return handle->owner->errorLevel ? TALOS_RT_INVALID_HANDLE : TALOS_RT_EOF;
    __int128 first = bound;
    if (indexed && expression.code == 1 && ascending)
      first += expression.bitWidth - 1;
    if (indexed && expression.code == 2 && !ascending)
      first -= expression.bitWidth - 1;
    __int128 index = ascending ? first - offset : first + offset;
    __int128 parentOffset = ascending ? static_cast<__int128>(right) - index
                                      : index - static_cast<__int128>(right);
    if (parentOffset < 0 || parentOffset > parentSource.info.bit_width ||
        width >
            parentSource.info.bit_width - static_cast<uint64_t>(parentOffset))
      return TALOS_RT_EOF;
    offset = static_cast<uint64_t>(parentOffset);
    selected.cursor = parent.cursor;
    selected.exactVpiType = parent.exactVpiType;
    source = parentSource;
  }
}

namespace {

// Pure selections preserve the underlying net bit's resolved strength. Other
// expressions have ordinary value strength; they are not aliases to a net.
talos_rt_status readSelectedNetStrength(__vpiHandle *handle,
                                        const VPIValueSource &initial,
                                        uint16_t &strength) {
  VPISelectedSpan span{};
  auto status = selectedObjectSpan(handle, initial, 1, true, span);
  if (status != TALOS_RT_OK)
    return status;
  if (span.info.kind != TALOS_RT_DESIGN_RECORD_NET)
    return TALOS_RT_EOF;
  return readNetStrength(handle, span.cursor, span.offset, strength)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_HANDLE;
}

} // namespace

bool vpi::isElementSelection(__vpiHandle *handle, VPIExpressionInfo *out) {
  if (handle->form != VPIObjectForm::Design || handle->statement)
    return false;
  VPIExpressionInfo expression{};
  if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                     &expression) != TALOS_RT_OK ||
      (expression.kind != vpiVarSelect &&
       !talos::reflection::isVPIExpressionMember(expression.kind,
                                                 expression.code)))
    return false;
  if (out)
    *out = expression;
  return true;
}

vpiHandle vpi::selectedElement(__vpiHandle *handle,
                               const VPIExpressionInfo &expression) {
  auto *context = handle->owner->context;
  __vpiHandle parent;
  parent.owner = handle->owner;
  parent.protectedObject = handle->protectedObject;
  if (talos_rt_cached_vpi_expression_operand(
          context, handle->cursor, 0, &parent.cursor, &parent.exactVpiType) !=
      TALOS_RT_OK)
    return nullptr;
  inheritExpressionContext(parent, *handle);
  const auto *access =
      talos::reflection::findVPIIndexedAccess(parent.exactVpiType);
  if (!access)
    return nullptr;
  std::vector<VPISelectionStep> steps;
  if (expression.kind != vpiVarSelect) {
    if (!appendAggregateMemberSelection(&parent, access->accessKind,
                                        expression.code - 1, steps))
      return nullptr;
  } else {
    talos_rt_design_cursor_v1 semantic{};
    if (!semanticCursorFor(&parent, semantic))
      return nullptr;
    for (uint32_t operand = 1; operand < expression.operandCount; ++operand) {
      __vpiHandle child;
      child.owner = handle->owner;
      int64_t index = 0;
      uint64_t ordinal = 0, extent = 0;
      talos_rt_design_semantic_type_info_v1 type{};
      if (talos_rt_cached_vpi_expression_operand(
              context, handle->cursor, operand, &child.cursor,
              &child.exactVpiType) != TALOS_RT_OK)
        return nullptr;
      inheritExpressionContext(child, *handle);
      if (!readKnownExpressionInteger(&child, index) ||
          !semanticTypeInfo(&parent, semantic, type) ||
          type.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
          !sourceIndexOrdinal(type.range_left, type.range_right, index, ordinal,
                              extent) ||
          !appendIndexedSelection(&parent, access->accessKind, index, steps))
        return nullptr;
      semantic = steps.back().semanticType;
    }
  }
  return makeIndexedHandle(&parent, parent.exactVpiType, access->accessKind,
                           std::move(steps));
}

bool vpi::isSourceSelection(__vpiHandle *handle, VPIExpressionInfo *out) {
  if (handle->form != VPIObjectForm::Design || handle->statement)
    return false;
  VPIExpressionInfo expression{};
  if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                     &expression) != TALOS_RT_OK ||
      !(talos::reflection::isVPIBitSelection(expression.kind) ||
        expression.kind == vpiPartSelect ||
        expression.kind == vpiIndexedPartSelect))
    return false;
  if (out)
    *out = expression;
  return true;
}

namespace {

struct VPISelectedObjectIdentity {
  uint32_t domain = 0;
  uint64_t backing = 0, offset = 0, width = 0;
  bool operator==(const VPISelectedObjectIdentity &other) const {
    return domain == other.domain && backing == other.backing &&
           offset == other.offset && width == other.width;
  }
};

bool selectedObjectIdentity(__vpiHandle *handle,
                            VPISelectedObjectIdentity &identity) {
  if (handle->form != VPIObjectForm::Design &&
      handle->form != VPIObjectForm::Indexed)
    return false;
  const auto *policy = valuePolicyFor(handle);
  VPIValueSource source{};
  VPISelectedSpan span{};
  if (!policy || !valueSourceFor(handle, *policy, source) ||
      selectedObjectSpan(handle, source, source.info.bit_width, false, span) !=
          TALOS_RT_OK)
    return false;
  // Physical state and immutable declarations occupy separate identity
  // domains. Equal parameter values never identify different declarations.
  if (span.info.kind == TALOS_RT_DESIGN_RECORD_STORAGE ||
      span.info.kind == TALOS_RT_DESIGN_RECORD_NET) {
    uint64_t stateOffset = 0;
    if (talos_rt_design_state_offset(handle->owner->context, span.cursor,
                                     span.offset, &stateOffset) != TALOS_RT_OK)
      return false;
    identity = {span.info.kind, 0, stateOffset, span.width};
    return true;
  }
  if (span.exactType == vpiParameter || span.exactType == vpiSpecParam) {
    identity = {TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, span.cursor.offset,
                span.offset, span.width};
    return true;
  }
  if (span.info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL) {
    // Source selections keep their occurrence after return, but 38.3 requires
    // a currently existing actual. Resolve the declaration in this invocation
    // before comparing allocation identity, including aliases to automatics.
    __vpiHandle actual;
    actual.owner = handle->owner;
    actual.cursor = span.cursor;
    inheritExpressionContext(actual, *handle);
    auto frame = handle->owner->frames.find(actual.frameActivation);
    if (!actual.localDeclarationID || frame == handle->owner->frames.end())
      return false;
    auto bound = frame->second.localReferences.find(actual.localDeclarationID);
    talos_rt_design_info_v1 declaration{};
    if (bound == frame->second.localReferences.end() ||
        talos_rt_cached_design_info(handle->owner->context, span.cursor,
                                    &declaration) != TALOS_RT_OK ||
        readFrameReference(handle->owner, bound->second, span.cursor,
                           declaration, span.offset, span.width, nullptr,
                           nullptr) != TALOS_RT_OK)
      return false;
    talos_rt_stable_handle_v1 decoded{};
    if (bound->second.kind <= 1 &&
        talos_rt_stable_handle_decode(bound->second.payload, &decoded) &&
        decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC &&
        decoded.offset >= 0 &&
        span.offset <= UINT64_MAX - uint64_t(decoded.offset)) {
      // Automatic allocation IDs occupy a domain separate from image records
      // and from bit offsets in the persistent design state.
      identity = {UINT32_MAX, decoded.id,
                  uint64_t(decoded.offset) + span.offset, span.width};
      return true;
    }
    setError(handle->owner,
             "selected alias backing identity is not yet available", vpiNotice);
  }
  // Other weak storage requires its exact live backing identity; a recipe
  // cursor alone cannot establish equivalence.
  return false;
}

} // namespace

// 37.58d2: a selected bit/span sees whole-parent uses and overlapping
// selections, not uses confined to unrelated bits. Candidate recipes are
// immutable; their indices are evaluated at this query's observation point.
talos_rt_status vpi::selectedUseRanges(__vpiHandle *handle,
                                       std::vector<VPIRelationRange> &ranges) {
  const auto *policy = valuePolicyFor(handle);
  VPIValueSource source{};
  VPISelectedSpan span{};
  if (!policy || !valueSourceFor(handle, *policy, source))
    return TALOS_RT_INVALID_HANDLE;
  auto status =
      selectedObjectSpan(handle, source, source.info.bit_width, false, span);
  if (status != TALOS_RT_OK)
    return status;
  std::vector<VPISelectedUseCandidate> candidates;
  status = talos_rt_cached_vpi_selected_use_candidates(
      handle->owner->context, span.cursor, source.exactType, candidates);
  if (status != TALOS_RT_OK)
    return status;
  std::unordered_set<uint64_t> seen;
  const auto *edge = talos::reflection::findVPITraversal(
      source.exactType, vpiUse, talos::reflection::VPITraversalMode::Iterate);
  if (!edge)
    return TALOS_RT_EOF;
  for (const auto &candidate : candidates) {
    if (candidate.selection.offset) {
      __vpiHandle selected;
      selected.owner = handle->owner;
      selected.cursor = candidate.selection;
      if (talos_rt_cached_vpi_type(handle->owner->context, selected.cursor,
                                   &selected.exactVpiType) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      inheritExpressionContext(selected, *handle);
      const auto *candidatePolicy = valuePolicyFor(&selected);
      VPIValueSource candidateSource{};
      VPISelectedSpan candidateSpan{};
      if (!candidatePolicy ||
          !valueSourceFor(&selected, *candidatePolicy, candidateSource))
        return TALOS_RT_INVALID_HANDLE;
      status = selectedObjectSpan(&selected, candidateSource,
                                  candidateSource.info.bit_width, false,
                                  candidateSpan);
      if (status == TALOS_RT_EOF)
        continue;
      if (status != TALOS_RT_OK)
        return status;
      if (candidateSpan.cursor.offset != span.cursor.offset ||
          candidateSpan.offset >= span.offset + span.width ||
          span.offset >= candidateSpan.offset + candidateSpan.width)
        continue;
    }
    for (uint64_t index = 0; index != candidate.owners.count; ++index) {
      talos_rt_design_cursor_v1 owner{};
      uint32_t kind = 0;
      bool statement = false;
      uint64_t token = candidate.owners.first + index;
      if (talos_rt_cached_vpi_relation_target(handle->owner->context, token,
                                              &owner, &kind,
                                              &statement) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      if (talos::reflection::vpiObjectSetContains(edge->targets, kind) &&
          seen.insert(owner.offset).second)
        ranges.push_back({token, 1});
    }
  }
  return ranges.empty() ? TALOS_RT_EOF : TALOS_RT_OK;
}

namespace {

struct VPINetConnectionRead {
  VPINetConnectionCandidate candidate;
  bool direct = true;
  uint64_t resultOffset = 0;
  uint64_t visibleWidth = UINT64_MAX;
};

// Preserve source dependencies without inferring Boolean influence. Only
// concatenation/replication transports exact result-bit offsets; an ordinary
// operator or an address read names the whole containing loading object.
talos_rt_status expandNetConnectionReads(
    __vpiHandle *handle, const VPINetConnectionCandidate &candidate,
    bool bitQuery, std::vector<VPINetConnectionRead> &reads) {
  auto *context = handle->owner->context;
  auto width = [&](talos_rt_design_cursor_v1 cursor, uint64_t &result) {
    VPIExpressionInfo recipe{};
    if (talos_rt_cached_vpi_expression(context, cursor, &recipe) ==
        TALOS_RT_OK) {
      result = recipe.bitWidth;
      return !recipe.sourceOnly && result;
    }
    // Width planning is immutable metadata inspection. Unrelated unbound
    // declarations/calls must not trigger value notices or require live state.
    talos_rt_design_info_v1 info{};
    if (talos_rt_cached_design_info(context, cursor, &info) != TALOS_RT_OK)
      return false;
    result = info.bit_width;
    return result != 0;
  };
  struct Pending {
    talos_rt_design_cursor_v1 cursor{};
    uint32_t kind = 0;
    bool addressOnly = false, direct = false;
    uint64_t offset = 0, visible = UINT64_MAX;
  };
  Pending root{candidate.expression,
               candidate.expressionKind,
               candidate.addressOnly,
               false,
               0,
               UINT64_MAX};
  uint64_t expressionWidth = 0, assignmentWidth = 0;
  if (!root.addressOnly && width(root.cursor, expressionWidth)) {
    VPIExpressionInfo recipe{};
    bool concatenation =
        talos_rt_cached_vpi_expression(context, root.cursor, &recipe) ==
            TALOS_RT_OK &&
        recipe.kind == vpiOperation &&
        (recipe.code == vpiConcatOp || recipe.code == vpiMultiConcatOp);
    if (candidate.ownerKind == vpiPrimTerm) {
      root.direct = true;
      root.visible = 1; // Primitive input expressions use their scalar result.
    } else if (candidate.peer.offset &&
               width(candidate.peer, assignmentWidth) &&
               (assignmentWidth <= expressionWidth || concatenation)) {
      root.direct = true;
      root.visible = std::min(assignmentWidth, expressionWidth);
    }
  }
  std::vector<Pending> pending{root};
  while (!pending.empty()) {
    Pending current = pending.back();
    pending.pop_back();
    VPIExpressionInfo recipe{};
    auto status =
        talos_rt_cached_vpi_expression(context, current.cursor, &recipe);
    if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
      return status;
    auto operand = [&](uint32_t index, Pending &child) {
      child = current;
      return talos_rt_cached_vpi_expression_operand(
          context, current.cursor, index, &child.cursor, &child.kind);
    };
    const bool selection =
        status == TALOS_RT_OK &&
        (recipe.kind == vpiPartSelect || recipe.kind == vpiIndexedPartSelect ||
         talos::reflection::isVPIBitSelection(recipe.kind));
    if (selection) {
      // Address reads do not depend on the validity of the selected data span.
      for (uint32_t index = 0; index != recipe.operandCount; ++index) {
        Pending child;
        if (operand(index, child) != TALOS_RT_OK)
          return TALOS_RT_INVALID_DESIGN;
        child.addressOnly = index == 0;
        child.direct = false;
        child.offset = 0;
        child.visible = UINT64_MAX;
        pending.push_back(child);
      }
      if (current.addressOnly)
        continue;
    } else if (status == TALOS_RT_OK && recipe.kind == vpiOperation) {
      bool concat = recipe.code == vpiConcatOp;
      bool repeat = recipe.code == vpiMultiConcatOp;
      if (current.addressOnly || !current.direct || recipe.sourceOnly ||
          (!concat && !repeat)) {
        for (uint32_t index = 0; index != recipe.operandCount; ++index) {
          Pending child;
          if (operand(index, child) != TALOS_RT_OK)
            return TALOS_RT_INVALID_DESIGN;
          child.direct = false;
          child.offset = 0;
          child.visible = UINT64_MAX;
          pending.push_back(child);
        }
        continue;
      }
      std::vector<std::pair<Pending, uint64_t>> data;
      uint64_t blockWidth = 0;
      for (uint32_t index = repeat ? 1 : 0; index != recipe.operandCount;
           ++index) {
        Pending child;
        uint64_t childWidth = 0;
        if (operand(index, child) != TALOS_RT_OK ||
            !width(child.cursor, childWidth) ||
            childWidth > UINT64_MAX - blockWidth)
          return TALOS_RT_INVALID_DESIGN;
        blockWidth += childWidth;
        data.push_back({child, childWidth});
      }
      if (!blockWidth || !recipe.bitWidth ||
          recipe.bitWidth % blockWidth != 0 ||
          (!repeat && recipe.bitWidth != blockWidth))
        return TALOS_RT_INVALID_DESIGN;
      uint64_t repetitions = repeat ? recipe.bitWidth / blockWidth : 1;
      // Vector queries return the same source occurrence once. The low copy
      // already covers every visible part of an operand in all later copies.
      if (!bitQuery)
        repetitions = 1;
      for (uint64_t repetition = 0; repetition != repetitions; ++repetition) {
        uint64_t offset = repetition * blockWidth;
        if (offset >= current.visible)
          break;
        for (auto child = data.rbegin(); child != data.rend(); ++child) {
          Pending next = child->first;
          if (offset >= current.visible) {
            // Clipping removes the data connection, not source addressing
            // reads within that expression. Later copies share these reads.
            next.addressOnly = true;
            next.direct = false;
            next.offset = 0;
            next.visible = UINT64_MAX;
          } else {
            if (offset > UINT64_MAX - current.offset)
              return TALOS_RT_INVALID_DESIGN;
            next.offset = current.offset + offset;
            next.visible = std::min(child->second, current.visible - offset);
          }
          pending.push_back(next);
          offset += child->second;
        }
      }
      continue;
    } else if (current.addressOnly) {
      continue;
    }
    if (current.kind != vpiNet && current.kind != vpiBitNet &&
        current.kind != vpiNetBit && current.kind != vpiPartSelect &&
        current.kind != vpiIndexedPartSelect)
      continue;
    VPINetConnectionRead read{candidate, current.direct, current.offset,
                              current.visible};
    read.candidate.expression = current.cursor;
    read.candidate.expressionKind = current.kind;
    reads.push_back(read);
  }
  return TALOS_RT_OK;
}

} // namespace

// 37.16d18/d19: derive connectivity from exact retained source roles and
// snapshot the selected simulation span at iterator construction.
talos_rt_status
vpi::selectedNetConnections(__vpiHandle *handle, uint32_t selector,
                            std::vector<VPIConnectionTarget> &targets) {
  const bool drivers = selector == vpiDriver || selector == vpiLocalDriver;
  const bool local = selector == vpiLocalDriver || selector == vpiLocalLoad;
  auto *context = handle->owner->context;
  const auto *policy = valuePolicyFor(handle);
  VPIValueSource source{};
  VPISelectedSpan query{};
  if (!policy || !valueSourceFor(handle, *policy, source))
    return TALOS_RT_INVALID_HANDLE;
  auto status =
      selectedObjectSpan(handle, source, source.info.bit_width, false, query);
  if (status != TALOS_RT_OK)
    return status;
  if (query.info.kind != TALOS_RT_DESIGN_RECORD_NET)
    return TALOS_RT_EOF;
  talos_rt_design_info_v1 declaration{};
  if (talos_rt_cached_design_info(context, query.cursor, &declaration) !=
      TALOS_RT_OK)
    return TALOS_RT_INVALID_DESIGN;
  const bool bitQuery = source.exactType == vpiNetBit;
  VPIFixedPropertyValue netType{};
  if (drivers && bitQuery &&
      talos_rt_cached_vpi_fixed_property(context, query.cursor, vpiNetType,
                                         &netType) == TALOS_RT_OK &&
      (netType.payload == vpiNettypeNet ||
       netType.payload == vpiNettypeNetSelect))
    return TALOS_RT_EOF;
  uint64_t queryOffset = 0;
  if (talos_rt_design_state_offset(context, query.cursor, query.offset,
                                   &queryOffset) != TALOS_RT_OK)
    return TALOS_RT_INVALID_DESIGN;
  talos_rt_design_cursor_v1 queryModule = query.cursor;
  if (local) {
    uint32_t kind = 0;
    for (;;) {
      if (talos_rt_cached_vpi_type(context, queryModule, &kind) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      if (kind == vpiModule)
        break;
      if (kind == vpiInterface || kind == vpiProgram ||
          talos_rt_cached_design_parent(context, queryModule, &queryModule) !=
              TALOS_RT_OK) {
        queryModule = {};
        break;
      }
    }
  }
  const auto *edge = talos::reflection::findVPITraversal(
      source.exactType, selector, talos::reflection::VPITraversalMode::Iterate);
  if (!edge)
    return TALOS_RT_EOF;
  auto append = [&](VPIConnectionTarget target) {
    if (!talos::reflection::vpiObjectSetContains(edge->targets, target.kind))
      return;
    // An indivisible read represents the whole assignment. Its bit objects
    // would duplicate that loading occurrence; concat-only offsets stay exact.
    if (bitQuery && target.kind == vpiContAssign)
      targets.erase(std::remove_if(targets.begin(), targets.end(),
                                   [&](const auto &other) {
                                     return other.cursor.offset ==
                                                target.cursor.offset &&
                                            other.kind == vpiContAssignBit;
                                   }),
                    targets.end());
    if (bitQuery && target.kind == vpiContAssignBit &&
        std::any_of(targets.begin(), targets.end(), [&](const auto &other) {
          return other.cursor.offset == target.cursor.offset &&
                 other.kind == vpiContAssign;
        }))
      return;
    if (std::none_of(targets.begin(), targets.end(), [&](const auto &other) {
          return target.cursor.offset == other.cursor.offset &&
                 target.kind == other.kind &&
                 target.assignmentOffset == other.assignmentOffset;
        }))
      targets.push_back(target);
  };
  // Interface/program local connectivity keeps its existing exact physical
  // rows. Do not merge their instances through an enclosing module.
  if (local && !queryModule.offset) {
    VPIRelationRange physical{};
    status = talos_rt_cached_vpi_relation_range(context, query.cursor, selector,
                                                true, &physical);
    if (status != TALOS_RT_OK)
      return status;
    for (uint64_t index = 0; index != physical.count; ++index) {
      VPIConnectionTarget target;
      if (talos_rt_cached_vpi_relation_target(context, physical.first + index,
                                              &target.cursor, &target.kind,
                                              &target.statement) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      append(target);
    }
    return targets.empty() ? TALOS_RT_EOF : TALOS_RT_OK;
  }
  std::vector<VPINetConnectionCandidate> candidates;
  status = talos_rt_cached_vpi_net_connection_candidates(context, drivers,
                                                         candidates);
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
    return status;
  std::vector<VPINetConnectionRead> reads;
  for (const auto &candidate : candidates) {
    if (local && candidate.module.offset != queryModule.offset)
      continue;
    if (drivers)
      reads.push_back({candidate, true, 0, UINT64_MAX});
    else {
      status = expandNetConnectionReads(handle, candidate, bitQuery, reads);
      if (status != TALOS_RT_OK)
        return status;
    }
  }
  std::unordered_set<uint64_t> derivedOwners;
  for (const auto &read : reads) {
    const auto &candidate = read.candidate;
    __vpiHandle expression;
    expression.owner = handle->owner;
    expression.cursor = candidate.expression;
    expression.exactVpiType = candidate.expressionKind;
    inheritExpressionContext(expression, *handle);
    const auto *expressionPolicy = valuePolicyFor(&expression);
    VPIValueSource actual{};
    VPISelectedSpan span{};
    // Every flattened data read has an exact declaration/select endpoint.
    if (candidate.expressionKind != vpiNet &&
        candidate.expressionKind != vpiBitNet &&
        candidate.expressionKind != vpiNetBit &&
        candidate.expressionKind != vpiPartSelect &&
        candidate.expressionKind != vpiIndexedPartSelect)
      continue;
    // Ignore unrelated declarations before evaluating any live index. A
    // selection elsewhere in the design need not have a readable index in
    // this activation. This structural pass does not infer a selected span.
    auto backing = candidate.expression;
    for (;;) {
      VPIExpressionInfo recipe{};
      if (talos_rt_cached_vpi_expression(context, backing, &recipe) !=
          TALOS_RT_OK)
        break;
      if (recipe.kind != vpiPartSelect && recipe.kind != vpiIndexedPartSelect &&
          !talos::reflection::isVPIBitSelection(recipe.kind)) {
        backing = {};
        break;
      }
      uint32_t kind = 0;
      if (talos_rt_cached_vpi_expression_operand(context, backing, 0, &backing,
                                                 &kind) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
    }
    talos_rt_design_info_v1 backingInfo{};
    uint64_t backingOffset = 0;
    if (!backing.offset ||
        talos_rt_cached_design_info(context, backing, &backingInfo) !=
            TALOS_RT_OK ||
        backingInfo.kind != TALOS_RT_DESIGN_RECORD_NET)
      continue;
    if (talos_rt_design_state_offset(context, backing, 0, &backingOffset) !=
        TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    if (backingOffset >= queryOffset + query.width ||
        queryOffset >= backingOffset + backingInfo.bit_width)
      continue;
    if (!expressionPolicy ||
        !valueSourceFor(&expression, *expressionPolicy, actual))
      return TALOS_RT_INVALID_HANDLE;
    status = selectedObjectSpan(&expression, actual, actual.info.bit_width,
                                false, span);
    if (status == TALOS_RT_EOF)
      continue;
    if (status != TALOS_RT_OK)
      return status;
    if (span.info.kind != TALOS_RT_DESIGN_RECORD_NET)
      continue;
    span.width = std::min(span.width, read.visibleWidth);
    if (!span.width)
      continue;
    uint64_t first = 0;
    if (talos_rt_design_state_offset(context, span.cursor, span.offset,
                                     &first) != TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    if (first >= queryOffset + query.width || queryOffset >= first + span.width)
      continue;
    derivedOwners.insert(candidate.owner.offset);
    if (candidate.ownerKind == vpiPort) {
      append({candidate.owner, vpiPort, false, UINT64_MAX});
      continue;
    }
    if (!bitQuery && query.width > 1 &&
        (candidate.expressionKind == vpiPartSelect ||
         candidate.expressionKind == vpiIndexedPartSelect) &&
        (first != queryOffset || span.width != query.width)) {
      append(
          {candidate.expression, candidate.expressionKind, false, UINT64_MAX});
      continue;
    }
    if (candidate.ownerKind == vpiPrimTerm) {
      // Inputs have a scalar result boundary; indivisible input operations
      // retain all their real operand reads without inventing a bit map.
      if (!drivers || span.width == 1)
        append({candidate.owner, vpiPrimTerm, false, UINT64_MAX});
      continue;
    }
    if (bitQuery && (drivers || read.direct)) {
      uint64_t offset = queryOffset - first;
      if (offset > UINT64_MAX - read.resultOffset)
        return TALOS_RT_INVALID_DESIGN;
      append({candidate.owner, vpiContAssignBit, true,
              read.resultOffset + offset});
    } else {
      append({candidate.owner, vpiContAssign, true, UINT64_MAX});
    }
  }
  // Preserve other retained connection families. Direct assignments and
  // terminals above are re-derived, including collapsed backing aliases.
  VPIRelationRange physical{};
  status = talos_rt_cached_vpi_relation_range(context, query.cursor, selector,
                                              true, &physical);
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
    return status;
  if (status == TALOS_RT_OK)
    for (uint64_t index = 0; index != physical.count; ++index) {
      VPIConnectionTarget target;
      if (talos_rt_cached_vpi_relation_target(context, physical.first + index,
                                              &target.cursor, &target.kind,
                                              &target.statement) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      if ((target.kind == vpiContAssign || target.kind == vpiPrimTerm) &&
          (bitQuery || derivedOwners.count(target.cursor.offset)))
        continue;
      // Other whole-vector relations have no selected-bit transport proof.
      if (!bitQuery || declaration.bit_width == 1)
        append(target);
    }
  return targets.empty() ? TALOS_RT_EOF : TALOS_RT_OK;
}

bool vpi::preparePrimitiveValue(__vpiHandle *handle, VPIValueSource &source) {
  auto *context = handle->owner->context;
  auto unavailable = [&]() {
    setError(handle->owner, "primitive value has no exact retained source",
             vpiNotice);
    return false;
  };
  auto direction = [&](talos_rt_design_cursor_v1 terminal) -> uint32_t {
    VPIFixedPropertyValue value{};
    if (talos_rt_cached_vpi_fixed_property(context, terminal, vpiDirection,
                                           &value) != TALOS_RT_OK)
      return 0;
    return static_cast<uint32_t>(value.payload);
  };
  talos_rt_design_cursor_v1 terminal = source.cursor;
  if (source.exactType != vpiPrimTerm) {
    VPIRelationRange terminals{};
    if (talos_rt_cached_vpi_relation_range(context, source.cursor, vpiPrimTerm,
                                           true, &terminals) != TALOS_RT_OK)
      return unavailable();
    uint32_t outputs = 0;
    for (uint64_t index = 0; index != terminals.count; ++index) {
      talos_rt_design_cursor_v1 candidate{};
      uint32_t kind = 0;
      bool statement = false;
      if (talos_rt_cached_vpi_relation_target(context, terminals.first + index,
                                              &candidate, &kind,
                                              &statement) != TALOS_RT_OK ||
          statement || kind != vpiPrimTerm)
        return unavailable();
      if (direction(candidate) == vpiOutput) {
        terminal = candidate;
        ++outputs;
      }
    }
    // Multiple-output primitives need a publication-equivalence proof: output
    // specify paths can differ even when the primitive truth function is
    // shared.
    if (outputs != 1)
      return unavailable();
  }
  uint16_t strength = 0;
  if (direction(terminal) == vpiOutput) {
    VPITerminalDriverBinding binding{};
    if (talos_rt_cached_vpi_terminal_driver(context, terminal, &binding) !=
            TALOS_RT_OK ||
        talos_rt_vpi_driver_strength(context, binding.lowStateOffset,
                                     binding.highStateOffset,
                                     &strength) != TALOS_RT_OK)
      return unavailable();
  } else if (source.exactType == vpiPrimTerm &&
             direction(terminal) == vpiInput) {
    VPIRelationRange expressions{};
    __vpiHandle expression;
    expression.owner = handle->owner;
    bool statement = false;
    if (talos_rt_cached_vpi_relation_range(context, terminal, vpiExpr, false,
                                           &expressions) != TALOS_RT_OK ||
        expressions.count != 1 ||
        talos_rt_cached_vpi_relation_target(
            context, expressions.first, &expression.cursor,
            &expression.exactVpiType, &statement) != TALOS_RT_OK ||
        statement)
      return unavailable();
    const auto *policy = valuePolicyFor(&expression);
    VPIValueSource actual{};
    if (!policy || !valueSourceFor(&expression, *policy, actual) ||
        actual.info.bit_width != 1 ||
        !valueRequirementsSatisfied(&expression, actual, *policy))
      return unavailable();
    auto netStrength = readSelectedNetStrength(&expression, actual, strength);
    if (netStrength != TALOS_RT_OK && netStrength != TALOS_RT_EOF)
      return unavailable();
    if (netStrength == TALOS_RT_EOF) {
      std::vector<uint64_t> value, unknown;
      if (!readValue(&expression, actual, value, unknown))
        return false;
      bool v = (value[0] & 1) != 0;
      bool u = (unknown[0] & 1) != 0;
      constexpr uint16_t strong0 = uint16_t{1} << 1;
      constexpr uint16_t strong1 = uint16_t{1} << 13;
      strength = u ? (v ? uint16_t{1} << 7 : strong0 | strong1)
                   : (v ? strong1 : strong0);
    }
  } else {
    return unavailable();
  }
  source.primitiveValue = true;
  source.primitiveStrength = strength;
  source.info.bit_width = 1;
  return true;
}

// Remember a successful general read of a fixed integral design object so the
// next vpi_get_value of this handle loads its bits directly. Everything the
// general path resolved for it is static: the object, its policy and type,
// and its state range (IEEE 1800-2023 38.15). Anything that is not (automatic
// frames, class objects, selections, expressions, frozen or managed values)
// keeps the general path.
void cacheValueRead(__vpiHandle *handle,
                    const talos::reflection::VPIValuePolicyDescriptor &policy,
                    const VPIValueSource &source, uint32_t semanticKind,
                    bool isSigned) {
  if (handle->kind != VPIHandleKind::Object ||
      handle->form != VPIObjectForm::Design || handle->dynamicObject ||
      handle->logicalProcess || handle->frameActivation ||
      handle->localDeclarationID || handle->expressionFrameActivation ||
      !handle->selectionSteps.empty() || source.form != VPIObjectForm::Design ||
      source.cursor.offset != handle->cursor.offset ||
      source.selectionBitOffset != 0 || source.primitiveValue ||
      source.policy != &policy || source.exactType == vpiStringVar) {
    handle->valueRead.uncacheable = true;
    return;
  }
  talos_rt_context *context = handle->owner->context;
  VPIExpressionInfo expression{};
  VPIFrozenValue frozen{};
  VPIClassMemberBinding member{};
  if (talos_rt_cached_vpi_expression(context, source.cursor, &expression) ==
          TALOS_RT_OK ||
      talos_rt_cached_vpi_frozen_value(context, source.cursor, &frozen) ==
          TALOS_RT_OK ||
      talos_rt_cached_vpi_class_member(context, source.cursor, &member) ==
          TALOS_RT_OK) {
    handle->valueRead.uncacheable = true;
    return;
  }
  uint64_t stateOffset = 0, stateWidth = 0;
  bool fourState = false;
  if (talos_rt_design_state_location(context, source.cursor, &stateOffset,
                                     &stateWidth, &fourState) != TALOS_RT_OK ||
      stateWidth > 64 || stateWidth != source.info.bit_width) {
    handle->valueRead.uncacheable = true;
    return;
  }
  auto &read = handle->valueRead;
  read.policy = &policy;
  read.semanticCursor = source.semanticCursor;
  read.hasSemanticCursor = source.hasSemanticCursor;
  read.info = source.info;
  read.exactType = source.exactType;
  read.semanticKind = semanticKind;
  read.isSigned = isSigned;
  read.stateOffset = stateOffset;
  read.stateWidth = stateWidth;
  read.fourState = fourState;
  read.ready = true;
}

static void readUdpTableEntry(__vpiHandle *handle, p_vpi_value destination) {
  using namespace talos::reflection;
  VPIFrozenValue row{};
  if (talos_rt_cached_vpi_frozen_value(handle->owner->context, handle->cursor,
                                       &row) != TALOS_RT_OK ||
      !isVPIUdpTableEntry(row.kindAndFlags)) {
    setError(handle->owner, "UDP table entry has no authored row", vpiInternal);
    return;
  }
  size_t symbols = row.payloadSize / 2;
  TALOS_RT_TRY {
    if (destination->format == vpiStringVal) {
      auto &text = handle->owner->valueStringScratch;
      text.clear();
      // LRM 56916–56922 and 72223–72237 describe the fields and show
      // decompiled rows without whitespace or a terminating semicolon.
      bool sequential = row.kindAndFlags & udpTableSequential;
      size_t inputs = symbols - (sequential ? 2 : 1);
      for (size_t index = 0; index < symbols; ++index) {
        if (index >= inputs)
          text.push_back(':');
        char first = row.payload[index * 2];
        char second = row.payload[index * 2 + 1];
        if (second)
          text.push_back('(');
        text.push_back(first);
        if (second) {
          text.push_back(second);
          text.push_back(')');
        }
      }
      destination->value.str = text.data();
    } else {
      // LRM 72081–72087 and 72232–72237. Four two-byte symbols fit
      // in each vector word pair, most-significant pair first.
      constexpr size_t symbolsPerVector = 4;
      auto &vector = handle->owner->vectorScratch;
      vector.assign((symbols - 1) / symbolsPerVector + 1, {});
      for (size_t index = 0; index < symbols; ++index) {
        size_t slot = index % symbolsPerVector;
        auto &word = vector[index / symbolsPerVector];
        auto &plane = slot < 2 ? word.aval : word.bval;
        uint32_t symbol =
            udpTableSymbol(row.payload[index * 2], row.payload[index * 2 + 1]);
        plane |= symbol << (slot % 2 == 0 ? 16 : 0);
      }
      destination->value.vector = vector.data();
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not format UDP table entry", vpiSystem);
  }
}

extern "C" TALOS_VPI_EXPORT void vpi_get_value(vpiHandle opaque,
                                               p_vpi_value destination) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = validate(opaque);
  if (!handle)
    return;
  if (!destination) {
    setError(handle->owner, "VPI value destination is null");
    return;
  }
  // A handle whose source was resolved once skips straight to its bits.
  const bool cached = handle->valueRead.ready;
  const talos::reflection::VPIValuePolicyDescriptor *policy = nullptr;
  VPIValueSource source{};
  if (cached) {
    const auto &read = handle->valueRead;
    policy = read.policy;
    source.form = VPIObjectForm::Design;
    source.cursor = handle->cursor;
    source.semanticCursor = read.semanticCursor;
    source.info = read.info;
    source.exactType = read.exactType;
    source.hasSemanticCursor = read.hasSemanticCursor;
    source.policy = policy;
  } else {
    if (!allowProtectedSource(handle, "vpi_get_value"))
      return;
    if (unretainedCallValue(handle))
      return;
    if (handle->form == VPIObjectForm::SnapshotValue &&
        (!handle->snapshot->readable ||
         (handle->snapshot->variableView && !handle->snapshot->integral &&
          (handle->snapshot->exactType == vpiUnionVar ||
           handle->snapshot->exactType == vpiStructVar ||
           handle->snapshot->array)))) {
      setError(handle->owner, "snapshot member has no whole readable value",
               vpiNotice);
      return;
    }
    if (handle->form == VPIObjectForm::SnapshotValue &&
        handle->snapshot->opType) {
      setError(handle->owner,
               "aggregate snapshot values are available through operands",
               vpiNotice);
      return;
    }
    policy = valuePolicyFor(handle);
    if (!policy)
      return;
    if (!valueSourceFor(handle, *policy, source))
      return;
    if (source.exactType == vpiConstant && !source.hasSemanticCursor &&
        source.form == VPIObjectForm::Design) {
      VPIFixedPropertyValue classification{};
      if (talos_rt_cached_vpi_fixed_property(handle->owner->context,
                                             source.cursor, vpiConstType,
                                             &classification) == TALOS_RT_OK &&
          classification.payload == vpiOneStepConst) {
        // IEEE 1800-2023 3.14.3. A step is exactly one global precision tick.
        if (destination->format == vpiObjTypeVal)
          destination->format = vpiTimeVal;
        if (destination->format == vpiTimeVal) {
          handle->owner->timeScratch = {vpiSimTime, 0, 1, 0.0};
          destination->value.time = &handle->owner->timeScratch;
        } else if (destination->format == vpiIntVal) {
          destination->value.integer = 1;
        } else {
          setError(handle->owner,
                   "value format is unavailable for a one-step constant",
                   vpiNotice);
        }
        return;
      }
    }
  }
  if (destination->format == vpiObjTypeVal &&
      handle->form == VPIObjectForm::IntegralConstant)
    destination->format = vpiIntVal;
  else if (destination->format == vpiObjTypeVal)
    if (!resolveObjectTypeValueFormat(handle, source, destination->format))
      return;
  if (!talos::reflection::acceptsVPIValueFormat(
          *source.policy, static_cast<uint32_t>(destination->format))) {
    setError(handle->owner, "value format is not valid for this VPI object",
             vpiNotice);
    return;
  }
  if (handle->form == VPIObjectForm::SnapshotValue &&
      handle->snapshot->isString && destination->format != vpiStringVal &&
      destination->format != vpiVectorVal) {
    setError(handle->owner,
             "a string constant requires vpiStringVal or vpiVectorVal",
             vpiNotice);
    return;
  }
  if (!cached &&
      (!valueRequirementsSatisfied(handle, source, *policy) ||
       (source.policy != policy &&
        !valueRequirementsSatisfied(handle, source, *source.policy))))
    return;
  const PLI_INT32 exactType = static_cast<PLI_INT32>(source.exactType);
  if (exactType == vpiTableEntry) {
    readUdpTableEntry(handle, destination);
    return;
  }
  VPIFrozenValue immutableValue{};
  bool immutableString =
      (exactType == vpiAttribute || exactType == vpiSpecParam) &&
      talos_rt_cached_vpi_frozen_value(handle->owner->context, source.cursor,
                                       &immutableValue) == TALOS_RT_OK &&
      immutableValue.kindAndFlags ==
          uint32_t(talos::reflection::FrozenValueKind::String);
  const bool managedStringSource =
      exactType == vpiStringVar && source.form != VPIObjectForm::SnapshotValue;
  std::optional<ContextTransaction> stringTransaction;
  std::optional<ManagedExecutionScope> stringManaged;
  if (managedStringSource) {
    stringTransaction.emplace(handle->owner->context);
    stringManaged.emplace(handle->owner->context);
    if (stringManaged->getStatus() != TALOS_RT_OK ||
        !stringManaged->getLane()) {
      setError(handle->owner, "managed string VPI query cannot enter GC scope",
               vpiInternal);
      return;
    }
  }
  std::vector<uint64_t> &value = handle->owner->readValueScratch;
  std::vector<uint64_t> &unknown = handle->owner->readUnknownScratch;
  talos_rt_managed_word_v1 rootedString = 0;
  std::optional<ScopedManagedWordRoot> stringRoot;
  if (managedStringSource) {
    if (!readManagedStateWord(handle, source, rootedString))
      return;
    if (talos_rt_v1_gc_candidate_root(handle->owner->context, rootedString,
                                      TALOS_RT_MANAGED_ROOT_KIND_STRING) !=
        rootedString) {
      setError(handle->owner, "invalid managed string in VPI design state",
               vpiInternal);
      return;
    }
    stringRoot.emplace(stringManaged->getLane(), &rootedString);
    if (stringRoot->getStatus() != TALOS_RT_OK ||
        talos_rt_validate_string(handle->owner->context, rootedString) !=
            TALOS_RT_OK) {
      setError(handle->owner, "invalid managed string in VPI design state",
               vpiInternal);
      return;
    }
  } else if (cached) {
    const auto &read = handle->valueRead;
    TALOS_RT_TRY {
      value.resize(1);
      unknown.resize(1);
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI value buffer is out of memory", vpiSystem);
      return;
    }
    if (talos_rt_read_state_word(handle->owner->context, read.stateOffset,
                                 read.stateWidth, read.fourState, value.data(),
                                 unknown.data()) != TALOS_RT_OK) {
      setError(handle->owner, "VPI design read failed");
      return;
    }
  } else if (!immutableString && !readValue(handle, source, value, unknown)) {
    return;
  }
  uint64_t width = source.info.bit_width;
  uint32_t semanticKind = TALOS_RT_DESIGN_SEMANTIC_UNKNOWN;
  if (cached) {
    semanticKind = handle->valueRead.semanticKind;
  } else if (source.hasSemanticCursor) {
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                  source.semanticCursor,
                                                  &semantic) == TALOS_RT_OK)
      semanticKind = semantic.kind;
  }
  const bool realSource = semanticKind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL ||
                          semanticKind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
                          semanticKind == TALOS_RT_DESIGN_SEMANTIC_REALTIME ||
                          exactType == vpiShortRealVar ||
                          exactType == vpiShortRealNet ||
                          exactType == vpiRealVar || exactType == vpiRealNet;
  const bool stringSource = immutableString ||
                            semanticKind == TALOS_RT_DESIGN_SEMANTIC_STRING ||
                            exactType == vpiStringVar;
  double sourceReal = 0;
  if (realSource) {
    if (!decodeRealBits(handle, exactType, width, value[0], sourceReal))
      return;
    if (destination->format == vpiRealVal) {
      destination->value.real = sourceReal;
      return;
    }
    if (destination->format == vpiStringVal) {
      char rendered[32]{};
      const int length =
          std::snprintf(rendered, sizeof(rendered), "%.16g", sourceReal);
      if (length < 0) {
        setError(handle->owner, "could not format real VPI value", vpiSystem);
        return;
      }
      TALOS_RT_TRY {
        handle->owner->valueStringScratch.assign(rendered,
                                                 static_cast<size_t>(length));
        destination->value.str = handle->owner->valueStringScratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not format real VPI value", vpiSystem);
      }
      return;
    }
    const long double rounded =
        std::round(static_cast<long double>(sourceReal));
    if (!std::isfinite(sourceReal) ||
        rounded <
            static_cast<long double>(std::numeric_limits<int64_t>::min()) ||
        rounded >
            static_cast<long double>(std::numeric_limits<int64_t>::max())) {
      setError(handle->owner, "real VPI value cannot be converted to integer",
               vpiNotice);
      return;
    }
    TALOS_RT_TRY {
      value.assign(1, static_cast<uint64_t>(static_cast<int64_t>(rounded)));
      unknown.assign(1, 0);
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not convert real VPI value", vpiSystem);
      return;
    }
    width = 64;
  } else if (stringSource) {
    char scratch[8]{};
    const char *bytes = nullptr;
    uint64_t size = 0;
    if (immutableString) {
      bytes = reinterpret_cast<const char *>(immutableValue.payload);
      size = immutableValue.payloadSize;
    } else if (handle->form == VPIObjectForm::SnapshotValue &&
               handle->snapshot->isString) {
      bytes = handle->snapshot->string.data();
      size = handle->snapshot->string.size();
    } else {
      talos_rt_string_v1 string =
          managedStringSource ? rootedString
                              : static_cast<talos_rt_string_v1>(value[0]);
      if (talos_rt_v1_string_view(string, scratch, &bytes, &size) !=
          TALOS_RT_OK) {
        setError(handle->owner, "could not read SystemVerilog string value",
                 vpiInternal);
        return;
      }
    }
    if (destination->format == vpiStringVal) {
      if (size > std::numeric_limits<size_t>::max()) {
        setError(handle->owner,
                 "SystemVerilog string exceeds VPI host capacity", vpiSystem);
        return;
      }
      TALOS_RT_TRY {
        handle->owner->valueStringScratch.assign(bytes ? bytes : "",
                                                 static_cast<size_t>(size));
        destination->value.str = handle->owner->valueStringScratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not materialize VPI string value",
                 vpiSystem);
      }
      return;
    }
    TALOS_RT_TRY {
      if (size > std::numeric_limits<size_t>::max() ||
          !packStringValue(
              std::string_view(bytes ? bytes : "", static_cast<size_t>(size)),
              value, unknown, width)) {
        setError(handle->owner,
                 "SystemVerilog string exceeds VPI host capacity", vpiSystem);
        return;
      }
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not convert VPI string value", vpiSystem);
      return;
    }
  }
  const bool isSigned = cached ? handle->valueRead.isSigned
                               : valueSigned(handle, source) || realSource;
  if (!cached && !handle->valueRead.uncacheable && !realSource && !stringSource)
    cacheValueRead(handle, *policy, source, semanticKind, isSigned);
  TALOS_RT_TRY {
    switch (destination->format) {
    case vpiVectorVal: {
      size_t words = 0;
      if (width != 0 && !checkedWordCount(width, 32, words)) {
        setError(handle->owner, "VPI vector result exceeds host capacity",
                 vpiSystem);
        return;
      }
      handle->owner->vectorScratch.resize(words);
      destination->value.vector = handle->owner->vectorScratch.data();
      for (size_t word = 0; word != words; ++word) {
        uint32_t a = 0, b = 0;
        for (unsigned bit = 0; bit != 32; ++bit) {
          size_t absolute = word * 32 + bit;
          if (absolute >= width)
            break;
          bool v = logicBit(value, absolute);
          bool u = logicBit(unknown, absolute);
          a |= static_cast<uint32_t>(v != u) << bit;
          b |= static_cast<uint32_t>(u) << bit;
        }
        destination->value.vector[word] = {a, b};
      }
      break;
    }
    case vpiIntVal: {
      uint32_t low = width == 0 ? 0 : value[0] & ~unknown[0];
      if (isSigned && width != 0 && width < 32 &&
          (low & (uint32_t{1} << (width - 1))))
        low |= ~uint32_t{0} << width;
      destination->value.integer = static_cast<PLI_INT32>(low);
      break;
    }
    case vpiScalarVal: {
      bool v = width != 0 && logicBit(value, 0);
      bool u = width != 0 && logicBit(unknown, 0);
      destination->value.scalar = !u ? (v ? vpi1 : vpi0) : (v ? vpiZ : vpiX);
      if (width != 0 &&
          (source.info.kind == TALOS_RT_DESIGN_RECORD_NET ||
           source.primitiveValue) &&
          u && !v) {
        const uint64_t offset = source.form == VPIObjectForm::Indexed
                                    ? source.selectionBitOffset
                                    : 0;
        uint16_t range = source.primitiveStrength;
        if (!source.primitiveValue &&
            !readNetStrength(handle, source.cursor, offset, range))
          return;
        constexpr uint16_t lowMask = (uint16_t{1} << 7) - 1;
        constexpr uint16_t highZ = uint16_t{1} << 7;
        constexpr uint16_t highMask = static_cast<uint16_t>(
            ((uint16_t{1} << 15) - 1) & ~(lowMask | highZ));
        if ((range & highZ) != 0 && (range & lowMask) != 0 &&
            (range & highMask) == 0)
          destination->value.scalar = vpiL;
        else if ((range & highZ) != 0 && (range & highMask) != 0 &&
                 (range & lowMask) == 0)
          destination->value.scalar = vpiH;
      }
      break;
    }
    case vpiRealVal:
      destination->value.real = static_cast<double>(
          width == 0 ? 0 : logicToReal(value, unknown, width, isSigned));
      break;
    case vpiBinStrVal:
      if (!formatRadixValue(handle->owner->valueStringScratch, value, unknown,
                            width, 1)) {
        setError(handle->owner, "VPI binary result exceeds host capacity",
                 vpiSystem);
        return;
      }
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    case vpiOctStrVal:
      if (!formatRadixValue(handle->owner->valueStringScratch, value, unknown,
                            width, 3)) {
        setError(handle->owner, "VPI octal result exceeds host capacity",
                 vpiSystem);
        return;
      }
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    case vpiHexStrVal:
      if (!formatRadixValue(handle->owner->valueStringScratch, value, unknown,
                            width, 4)) {
        setError(handle->owner, "VPI hexadecimal result exceeds host capacity",
                 vpiSystem);
        return;
      }
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    case vpiDecStrVal:
      if (width == 0)
        handle->owner->valueStringScratch = "0";
      else
        formatDecimalValue(handle->owner->valueStringScratch, value, unknown,
                           width, isSigned);
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    case vpiStringVal: {
      size_t byteCount = 0;
      if (width != 0 && !checkedWordCount(width, 8, byteCount)) {
        setError(handle->owner, "VPI string result exceeds host capacity",
                 vpiSystem);
        return;
      }
      handle->owner->valueStringScratch.assign(byteCount, '\0');
      for (size_t byte = 0; byte != byteCount; ++byte) {
        uint8_t character = 0;
        for (unsigned bit = 0; bit != 8; ++bit) {
          const uint64_t absolute = static_cast<uint64_t>(byte) * 8 + bit;
          if (absolute < width && logicBit(value, absolute) &&
              !logicBit(unknown, absolute))
            character |= uint8_t{1} << bit;
        }
        handle->owner->valueStringScratch[byteCount - 1 - byte] =
            character == 0 ? ' ' : static_cast<char>(character);
      }
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    }
    case vpiTimeVal:
      handle->owner->timeScratch = {};
      handle->owner->timeScratch.type = vpiSimTime;
      if (width != 0) {
        const uint64_t integral = value[0] & ~unknown[0];
        handle->owner->timeScratch.high =
            static_cast<PLI_UINT32>(integral >> 32);
        handle->owner->timeScratch.low = static_cast<PLI_UINT32>(integral);
      }
      destination->value.time = &handle->owner->timeScratch;
      break;
    case vpiStrengthVal: {
      if (width > std::numeric_limits<size_t>::max()) {
        setError(handle->owner, "VPI strength result exceeds host capacity",
                 vpiSystem);
        return;
      }
      handle->owner->strengthScratch.resize(static_cast<size_t>(width));
      const bool net = source.info.kind == TALOS_RT_DESIGN_RECORD_NET;
      for (uint64_t bit = 0; bit != width; ++bit) {
        const bool v = logicBit(value, bit);
        const bool u = logicBit(unknown, bit);
        s_vpi_strengthval &strength =
            handle->owner->strengthScratch[static_cast<size_t>(bit)];
        strength.logic = !u ? (v ? vpi1 : vpi0) : (v ? vpiZ : vpiX);
        strength.s0 = vpiStrongDrive;
        strength.s1 = vpiStrongDrive;
        if (source.primitiveValue) {
          decodeStrengthRange(source.primitiveStrength, strength.s0,
                              strength.s1);
        } else if (source.exactType == vpiNetBit && isSourceSelection(handle)) {
          uint16_t range = 0;
          if (readSelectedNetStrength(handle, source, range) != TALOS_RT_OK) {
            setError(handle->owner, "selected net bit strength is unavailable",
                     vpiNotice);
            return;
          }
          decodeStrengthRange(range, strength.s0, strength.s1);
        } else if (net) {
          uint16_t range = 0;
          const uint64_t base = source.form == VPIObjectForm::Indexed
                                    ? source.selectionBitOffset
                                    : 0;
          if (bit > UINT64_MAX - base) {
            setError(handle->owner, "VPI net strength offset is out of range",
                     vpiInternal);
            return;
          }
          const uint64_t offset = base + bit;
          if (!readNetStrength(handle, source.cursor, offset, range))
            return;
          decodeStrengthRange(range, strength.s0, strength.s1);
        }
      }
      destination->value.strength = handle->owner->strengthScratch.data();
      break;
    }
    default:
      setError(handle->owner, "unsupported VPI read format", vpiInternal);
      break;
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(handle->owner, "VPI value result is out of memory", vpiSystem);
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not convert VPI value", vpiInternal);
  }
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_compare_objects(vpiHandle first,
                                                          vpiHandle second) {
  VPICallScope vpiCallScope;
  __vpiHandle *left = findHandle(first);
  __vpiHandle *right = findHandle(second);
  if (!left || !right || left->kind != right->kind)
    return 0;
  if (left->kind == VPIHandleKind::Callback ||
      left->kind == VPIHandleKind::ScheduledEvent ||
      left->kind == VPIHandleKind::SystemTf ||
      left->kind == VPIHandleKind::TimeQueue)
    return left->form == right->form &&
           left->cursor.offset == right->cursor.offset;
  if (left->kind == VPIHandleKind::InterModPath)
    return left->interModPathEndpoints.size() ==
               right->interModPathEndpoints.size() &&
           std::equal(left->interModPathEndpoints.begin(),
                      left->interModPathEndpoints.end(),
                      right->interModPathEndpoints.begin(),
                      sameInterModPathEndpoint);
  if (left->kind != VPIHandleKind::Object) {
    setError(left->owner, "VPI handle kind does not denote an object");
    return 0;
  }
  if (left->form == VPIObjectForm::ContAssignBit ||
      right->form == VPIObjectForm::ContAssignBit)
    return left->owner == right->owner && left->form == right->form &&
           left->cursor.offset == right->cursor.offset &&
           left->assignmentOffset == right->assignmentOffset;
  if (left->form == VPIObjectForm::SnapshotValue ||
      right->form == VPIObjectForm::SnapshotValue)
    return left->form == right->form &&
           (left->snapshot == right->snapshot ||
            (left->snapshot->bitSelection && right->snapshot->bitSelection &&
             left->snapshot->parent == right->snapshot->parent &&
             left->snapshot->bitIndex == right->snapshot->bitIndex));
  if (left->form == VPIObjectForm::Frame || right->form == VPIObjectForm::Frame)
    return left->form == right->form &&
           left->frameActivation == right->frameActivation;
  if (left->form == VPIObjectForm::Thread ||
      right->form == VPIObjectForm::Thread)
    return left->form == right->form &&
           left->logicalProcess == right->logicalProcess;
  if (left->form == VPIObjectForm::ClassObject ||
      right->form == VPIObjectForm::ClassObject)
    return left->form == right->form &&
           left->dynamicIdentity == right->dynamicIdentity;
  if (isSourceSelection(left) || isSourceSelection(right)) {
    VPISelectedObjectIdentity a{}, b{};
    return left->owner == right->owner && selectedObjectIdentity(left, a) &&
           selectedObjectIdentity(right, b) && a == b;
  }
  if (left->dynamicIdentity != right->dynamicIdentity ||
      left->frameActivation != right->frameActivation ||
      left->localDeclarationID != right->localDeclarationID)
    return 0;
  bool sameDeclaration = left->cursor.offset == right->cursor.offset;
  if (!sameDeclaration) {
    VPIClassMemberBinding a{}, b{};
    if (talos_rt_cached_vpi_class_member(left->owner->context, left->cursor,
                                         &a) == TALOS_RT_OK &&
        talos_rt_cached_vpi_class_member(right->owner->context, right->cursor,
                                         &b) == TALOS_RT_OK &&
        !a.isMethod && !b.isMethod && a.classID == b.classID &&
        a.isStatic == b.isStatic)
      sameDeclaration =
          a.isStatic ? a.backingStorage.offset == b.backingStorage.offset &&
                           a.staticEventID == b.staticEventID
                     : a.byteOffset == b.byteOffset;
  }
  bool sameSelection =
      left->selectionRootType == right->selectionRootType &&
      left->selectionAccessKind == right->selectionAccessKind &&
      left->selectionBitOffset == right->selectionBitOffset &&
      left->liveArrayRange == right->liveArrayRange &&
      left->selectionSteps.size() == right->selectionSteps.size() &&
      std::equal(
          left->selectionSteps.begin(), left->selectionSteps.end(),
          right->selectionSteps.begin(),
          [](const VPISelectionStep &a, const VPISelectionStep &b) {
            return a.physicalType.offset == b.physicalType.offset &&
                   a.semanticType.offset == b.semanticType.offset &&
                   a.bitOffset == b.bitOffset && a.bitWidth == b.bitWidth &&
                   a.index == b.index &&
                   a.selectionOrdinal == b.selectionOrdinal &&
                   a.exactVpiType == b.exactVpiType &&
                   a.memberSemanticParent.offset ==
                       b.memberSemanticParent.offset &&
                   a.packed == b.packed &&
                   a.arrayDimension == b.arrayDimension &&
                   a.memberSelection == b.memberSelection &&
                   a.aggregateBoundary == b.aggregateBoundary &&
                   a.suppressSemanticDimension == b.suppressSemanticDimension &&
                   a.managedContainer == b.managedContainer &&
                   sameAssociativeSelection(a.associativeKey, b.associativeKey);
          });
  return left->form == right->form && sameDeclaration &&
         left->semanticCursor.offset == right->semanticCursor.offset &&
         left->semanticEdge == right->semanticEdge &&
         left->suppressSemanticAlias == right->suppressSemanticAlias &&
         left->suppressSemanticDimension == right->suppressSemanticDimension &&
         left->integralValue == right->integralValue && sameSelection;
}
