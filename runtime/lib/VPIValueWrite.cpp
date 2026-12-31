//===- VPIValueWrite.cpp - Writing object values --------------------------===//
//
// Decoding values, writing selections, named events, scheduled puts, and
// vpi_put_value.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "OwnerRevocation.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "VPIDesignForce.h"
#include "VPIHandleToken.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>

using namespace talos::runtime::vpi;

namespace {

// IEEE 1800-2023 38.15 Table 38-3 (lrm-2023.txt:71949-71963)
// distinguishes mixed groups with uppercase X/Z on reads. Either case on
// input supplies an X or Z for the whole group, since the individual bits
// of a mixed group cannot be recovered.
bool decodeRadixValue(__vpiHandle *handle, std::string_view text,
                      uint64_t width, unsigned digitBits,
                      std::vector<uint64_t> &value,
                      std::vector<uint64_t> &unknown) {
  uint64_t offset = 0;
  for (auto it = text.rbegin(); it != text.rend(); ++it) {
    const char c = *it;
    if (c == '_')
      continue;
    const bool x = c == 'x' || c == 'X';
    const bool z = c == 'z' || c == 'Z' || (digitBits == 1 && c == '?');
    constexpr unsigned invalidDigit = 16;
    unsigned digit = invalidDigit;
    if (c >= '0' && c <= '9')
      digit = c - '0';
    else if (c >= 'a' && c <= 'f')
      digit = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      digit = c - 'A' + 10;
    if (!x && !z && digit >= (1u << digitBits)) {
      const char *message = digitBits == 1 ? "invalid binary digit in VPI write"
                            : digitBits == 3
                                ? "invalid octal digit in VPI write"
                                : "invalid hexadecimal digit in VPI write";
      setError(handle->owner, message);
      return false;
    }
    // Retain the least significant bits and validate even discarded digits.
    const unsigned bits = std::min<uint64_t>(digitBits, width - offset);
    for (unsigned bit = 0; bit < bits; ++bit) {
      if (z || (!x && (digit & (1u << bit))))
        setLogicBit(value, offset + bit);
      if (x || z)
        setLogicBit(unknown, offset + bit);
    }
    offset += bits;
  }
  return true;
}

// Table 38-3 specifies decimal digits (lrm-2023.txt:71957). Keep the
// low limbs of the unsigned magnitude as each digit is accumulated.
bool decodeDecimalValue(__vpiHandle *handle, std::string_view text,
                        std::vector<uint64_t> &value) {
  bool haveDigit = false;
  for (char digit : text) {
    if (digit == '_')
      continue;
    if (digit < '0' || digit > '9') {
      setError(handle->owner, "invalid decimal digit in VPI write");
      return false;
    }
    haveDigit = true;
    uint64_t carry = digit - '0';
    for (uint64_t &word : value) {
      const unsigned __int128 accumulated =
          static_cast<unsigned __int128>(word) * 10 + carry;
      word = static_cast<uint64_t>(accumulated);
      carry = static_cast<uint64_t>(accumulated >> 64);
    }
  }
  if (!haveDigit)
    setError(handle->owner, "empty decimal value in VPI write");
  return haveDigit;
}

} // namespace

bool vpi::decodeValue(__vpiHandle *handle, const s_vpi_value *source,
                      uint64_t width, PLI_INT32 exactType,
                      std::vector<uint64_t> &value,
                      std::vector<uint64_t> &unknown) {
  if (!source) {
    setError(handle->owner, "VPI write value is null");
    return false;
  }
  TALOS_RT_TRY {
    size_t limbs = 0;
    if (!checkedWordCount(width, 64, limbs)) {
      setError(handle->owner, "invalid VPI write width");
      return false;
    }
    value.assign(limbs, 0);
    unknown.assign(limbs, 0);
    const bool realTarget = isShortRealVPIType(exactType) ||
                            exactType == vpiRealVar || exactType == vpiRealNet;
    // IEEE 1800-2023 38.34 (lrm-2023.txt:73552-73554) uses the input
    // encodings in 38.15 Table 38-3 (lrm-2023.txt:71945-71982).
    switch (source->format) {
    case vpiVectorVal:
      if (!source->value.vector)
        return false;
      for (size_t bit = 0; bit < width; ++bit) {
        size_t word = bit / 32;
        uint32_t mask = uint32_t{1} << (bit % 32);
        bool b = (source->value.vector[word].bval & mask) != 0;
        bool a = (source->value.vector[word].aval & mask) != 0;
        if (a != b)
          value[bit / 64] |= uint64_t{1} << (bit % 64);
        if (b)
          unknown[bit / 64] |= uint64_t{1} << (bit % 64);
      }
      break;
    case vpiIntVal:
      if (source->value.integer < 0)
        std::fill(value.begin(), value.end(), UINT64_MAX);
      value[0] = (value[0] & ~UINT64_C(0xffffffff)) |
                 static_cast<uint32_t>(source->value.integer);
      break;
    case vpiScalarVal:
      if (source->value.scalar == vpi1)
        value[0] = 1;
      else if (source->value.scalar == vpiX) {
        unknown[0] = 1;
      } else if (source->value.scalar == vpiZ) {
        value[0] = 1;
        unknown[0] = 1;
      } else if (source->value.scalar != vpi0) {
        setError(handle->owner, "invalid VPI scalar value");
        return false;
      }
      break;
    case vpiRealVal:
      if (!encodeRealBits(handle, exactType, width, source->value.real,
                          value[0]))
        return false;
      break;
    case vpiBinStrVal:
    case vpiOctStrVal:
    case vpiDecStrVal:
    case vpiHexStrVal: {
      if (!source->value.str) {
        setError(handle->owner, "VPI digit string is null");
        return false;
      }
      const std::string_view text(source->value.str);
      // Four bits per digit also bounds the size of a decimal magnitude.
      const unsigned digitBits = source->format == vpiBinStrVal   ? 1
                                 : source->format == vpiOctStrVal ? 3
                                                                  : 4;
      // Keep the existing binary put behavior. The new numeric formats
      // convert to real without truncating the intermediate integer.
      const bool convertToReal = realTarget && source->format != vpiBinStrVal;
      uint64_t decodedWidth = width;
      if (convertToReal) {
        size_t decodedLimbs = 0;
        if (text.size() > UINT64_MAX / digitBits) {
          setError(handle->owner, "VPI digit string exceeds host capacity",
                   vpiSystem);
          return false;
        }
        decodedWidth = std::max<uint64_t>(1, uint64_t{text.size()} * digitBits);
        if (!checkedWordCount(decodedWidth, 64, decodedLimbs)) {
          setError(handle->owner, "VPI digit string exceeds host capacity",
                   vpiSystem);
          return false;
        }
        value.assign(decodedLimbs, 0);
        unknown.assign(decodedLimbs, 0);
      }
      const bool decoded = source->format == vpiDecStrVal
                               ? decodeDecimalValue(handle, text, value)
                               : decodeRadixValue(handle, text, decodedWidth,
                                                  digitBits, value, unknown);
      if (!decoded)
        return false;
      if (convertToReal) {
        const auto number = static_cast<double>(
            logicToReal(value, unknown, decodedWidth, /*isSigned=*/false));
        value.resize(limbs);
        unknown.assign(limbs, 0);
        return encodeRealBits(handle, exactType, width, number, value[0]);
      }
      break;
    }
    case vpiStringVal:
      // 38.34 (lrm-2023.txt:73597-73598) forbids this format for real
      // variables and real system function returns.
      if (realTarget) {
        setError(handle->owner,
                 "vpiStringVal is not valid for a real VPI write");
        return false;
      }
      if (!source->value.str) {
        setError(handle->owner, "VPI string is null");
        return false;
      }
      packStringBits(source->value.str, width, value);
      break;
    case vpiTimeVal: {
      // Table 38-3 defines a two-word integer (lrm-2023.txt:71975).
      // Figure 38-14 assigns those words to vpiSimTime (73661-73668).
      const s_vpi_time *time = source->value.time;
      if (!time || time->type != vpiSimTime) {
        setError(handle->owner, "vpiTimeVal write requires vpiSimTime");
        return false;
      }
      constexpr unsigned timeWordBits = std::numeric_limits<PLI_UINT32>::digits;
      const uint64_t ticks = (uint64_t{time->high} << timeWordBits) | time->low;
      if (realTarget)
        return encodeRealBits(handle, exactType, width,
                              static_cast<double>(ticks), value[0]);
      value[0] = ticks;
      break;
    }
    default:
      setError(handle->owner, "unsupported VPI value format");
      return false;
    }
    maskValueWidth(value, width);
    maskValueWidth(unknown, width);
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not decode VPI value", vpiSystem);
    return false;
  }
}

namespace {

// Resolves the executable identity of a named event handle (IEEE 1800-2023
// 37.27). The caller holds a context transaction and a managed scope.
bool namedEventID(__vpiHandle *source, uint64_t &eventID) {
  eventID = UINT64_MAX;
  VPIClassMemberBinding member{};
  auto status = talos_rt_cached_vpi_class_member(source->owner->context,
                                                 source->cursor, &member);
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF) {
    setError(source->owner, "named event VPI class binding is invalid",
             vpiInternal);
    return false;
  }
  const bool staticEvent = status == TALOS_RT_OK && member.isStatic &&
                           member.staticEventID != UINT64_MAX;
  if (staticEvent) {
    eventID = member.staticEventID;
  } else {
    status = source->form == VPIObjectForm::Design
                 ? talos_rt_cached_vpi_event_binding(source->owner->context,
                                                     source->cursor, &eventID)
                 : TALOS_RT_EOF;
    if (status != TALOS_RT_OK && status != TALOS_RT_EOF) {
      setError(source->owner, "named event VPI executable binding is invalid",
               vpiInternal);
      return false;
    }
    if (status == TALOS_RT_EOF && source->form == VPIObjectForm::Design) {
      VPIEventCellBinding cell{};
      status = talos_rt_cached_vpi_event_array_cell(source->owner->context,
                                                    source->cursor, &cell);
      if (status == TALOS_RT_OK) {
        uint64_t unknown = 0;
        status =
            talos_rt_read_design_slice(source->owner->context, cell.storage,
                                       cell.bitOffset, 64, &eventID, &unknown);
        if (status != TALOS_RT_OK || unknown) {
          setError(source->owner, "named event VPI array cell read failed",
                   vpiInternal);
          return false;
        }
      } else if (status != TALOS_RT_EOF) {
        setError(source->owner, "named event VPI array binding is invalid",
                 vpiInternal);
        return false;
      }
    }
    if (status == TALOS_RT_EOF) {
      // Event variables and selected class event fields hold the executable
      // event identity. Source-only declaration anchors carry no such value.
      talos_rt_design_info_v1 info{};
      if (!infoFor(source, info))
        return false;
      if (info.type_offset == 0 || info.bit_width != 64) {
        setError(source->owner, "named event has no executable event binding",
                 vpiNotice);
        return false;
      }
      if (!readManagedStateWord(source, eventID))
        return false;
    }
  }
  return true;
}

} // namespace

vpiHandle vpi::namedEventWaitingProcesses(__vpiHandle *source) {
  if (source->classDefinitionOrigin) {
    setError(source->owner, "a lexical named event has no readable actual",
             vpiNotice);
    return nullptr;
  }
  ContextTransaction transaction(source->owner->context);
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "named event VPI query cannot enter GC scope",
             vpiInternal);
    return nullptr;
  }
  uint64_t eventID = UINT64_MAX;
  if (!namedEventID(source, eventID))
    return nullptr;
  std::vector<uint64_t> processes;
  auto status =
      talos_rt_named_event_waiters(source->owner->context, eventID, processes);
  if (status != TALOS_RT_OK) {
    setError(source->owner, "named event VPI waiter query failed",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return nullptr;
  }
  return makeThreadIterator(source, vpiWaitingProcesses, std::move(processes));
}

// Reports a design write the runtime refused. A writable net refuses a put
// (IEEE 1800-2023 38.34) only when it is in a switch network, has a delay or
// stores charge, which change how it takes its drivers' value.
void vpi::reportWriteFailure(VPIState *state,
                             const talos_rt_design_info_v1 &root,
                             talos_rt_status status) {
  if (status == TALOS_RT_PERMISSION_DENIED &&
      root.kind == TALOS_RT_DESIGN_RECORD_NET &&
      (root.capabilities & TALOS_RT_DESIGN_CAP_WRITE) != 0)
    setError(state,
             "writes to a net in a switch network, with a delay or with "
             "charge storage are not supported",
             vpiNotice);
  else if (root.kind == TALOS_RT_DESIGN_RECORD_STORAGE &&
           (root.capabilities & TALOS_RT_DESIGN_CAP_UNSTORED_VARIABLE) != 0)
    setError(state,
             "an argument or return variable of this function or task cannot "
             "be written",
             vpiNotice);
  else
    setError(state, "VPI write failed");
}

// Whether a selection passes through a member of a tagged union, whose tag
// a member write would bypass (IEEE 1800-2023 7.3.2).
bool vpi::selectsTaggedUnionMember(__vpiHandle *handle) {
  talos_rt_design_info_v1 root{};
  if (talos_rt_cached_design_info(handle->owner->context, handle->cursor,
                                  &root) != TALOS_RT_OK)
    return false;
  talos_rt_design_cursor_v1 parent{root.type_offset};
  for (const VPISelectionStep &step : handle->selectionSteps) {
    talos_rt_design_type_info_v1 type{};
    if (step.memberSelection &&
        talos_rt_cached_design_type_info(handle->owner->context, parent,
                                         &type) == TALOS_RT_OK &&
        type.kind == TALOS_RT_DESIGN_TYPE_UNION &&
        (type.flags & TALOS_RT_DESIGN_TYPE_TAGGED) != 0)
      return true;
    parent = step.physicalType;
  }
  return false;
}

// Copies the low `width` bits of `from` into `to` starting at bit `offset`.
void vpi::depositBits(std::vector<uint64_t> &to, uint64_t offset,
                      const uint64_t *from, uint64_t width) {
  for (uint64_t done = 0; done < width; done += 64) {
    const uint64_t chunk = std::min<uint64_t>(64, width - done);
    const uint64_t mask =
        chunk == 64 ? ~uint64_t{0} : (uint64_t{1} << chunk) - 1;
    const uint64_t bits = from[done / 64] & mask;
    const uint64_t position = offset + done;
    const size_t word = static_cast<size_t>(position / 64);
    const unsigned shift = static_cast<unsigned>(position % 64);
    to[word] = (to[word] & ~(mask << shift)) | (bits << shift);
    if (shift != 0 && shift + chunk > 64)
      to[word + 1] =
          (to[word + 1] & ~(mask >> (64 - shift))) | (bits >> (64 - shift));
  }
}

namespace {

bool prepareVPIMutationUnlocked(VPIState *state) {
  if (talos_rt_aot_prepare_vpi_mutation_unlocked(state->context) == TALOS_RT_OK)
    return true;
  setError(state, "VPI mutation could not separate native publication state",
           vpiSystem);
  return false;
}

} // namespace

bool vpi::writeSelection(VPIState *state, talos_rt_design_cursor_v1 storage,
                         uint64_t offset, const uint64_t *value,
                         const uint64_t *unknown, uint64_t width,
                         DesignWritePropagation propagation,
                         std::optional<VPINetWord> word) {
  talos_rt_context *context = state->context;
  talos_rt_design_info_v1 root{};
  if (talos_rt_cached_design_info(context, storage, &root) != TALOS_RT_OK ||
      root.bit_width == 0 || offset > root.bit_width ||
      width > root.bit_width - offset) {
    setError(state, "selected VPI write has an invalid layout", vpiInternal);
    return false;
  }
  // Keep the read and the write one transaction so no other write lands
  // between them.
  ContextTransaction transaction(context);
  {
    ContextMutexLock lock(context);
    if (!prepareVPIMutationUnlocked(state))
      return false;
  }
  if (root.kind == TALOS_RT_DESIGN_RECORD_NET) {
    uint64_t stateOffset = 0;
    auto status =
        talos_rt_design_state_offset(context, storage, 0, &stateOffset);
    bool connected = false;
    if (status == TALOS_RT_OK)
      status = talos_rt_design_net_is_connected(
          context, stateOffset, stateOffset + root.bit_width, &connected);
    // IEEE 1800-2023 38.34 (lrm-2023.txt:73592-73595): a net put holds
    // against its drivers. Rewriting sibling bits would replace their
    // existing holds and could give them a different release condition.
    if (status == TALOS_RT_OK && connected) {
      auto net = word.value_or(VPINetWord{0, root.bit_width});
      status = talos_rt_deposit_design_nets(
          context, stateOffset + net.offset, net.width, offset - net.offset,
          width, reinterpret_cast<const uint8_t *>(value),
          reinterpret_cast<const uint8_t *>(unknown), propagation);
    }
    if (status != TALOS_RT_OK)
      reportWriteFailure(state, root, status);
    if (status != TALOS_RT_OK || connected)
      return status == TALOS_RT_OK;
  }
  // For ordinary storage the observers and force masks compare old and new
  // bits, so a whole-root write publishes only changes in the selection.
  TALOS_RT_TRY {
    const size_t limbs = static_cast<size_t>((root.bit_width + 63) / 64);
    std::vector<uint64_t> rootValue(limbs), rootUnknown(limbs);
    if (talos_rt_v1_design_read(context, storage, rootValue.data(),
                                rootUnknown.data(),
                                root.bit_width) != TALOS_RT_OK) {
      setError(state, "VPI write failed");
      return false;
    }
    depositBits(rootValue, offset, value, width);
    depositBits(rootUnknown, offset, unknown, width);
    talos_rt_status status = talos_rt_write_design_value(
        context, storage, rootValue.data(), rootUnknown.data(), root.bit_width,
        propagation);
    if (status == TALOS_RT_OK &&
        propagation == DesignWritePropagation::Suppress) {
      uint64_t stateOffset = 0;
      status =
          talos_rt_design_state_offset(context, storage, offset, &stateOffset);
      if (status == TALOS_RT_OK) {
        ContextMutexLock lock(context);
        status = talos_rt_vpi_sync_quiet_change_unlocked(context, stateOffset,
                                                         width);
      }
    }
    if (status != TALOS_RT_OK)
      reportWriteFailure(state, root, status);
    return status == TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "VPI write buffer is out of memory", vpiSystem);
    return false;
  }
}

namespace {

// IEEE 1800-2023 38.34: a put to a named event toggles it like `->`; the
// value is ignored and value_p may be NULL. A delay mode schedules the toggle
// (schedulePut).
vpiHandle triggerNamedEvent(__vpiHandle *handle, PLI_INT32 flags) {
  if (flags != vpiNoDelay) {
    setError(handle->owner, "a named event cannot be forced or released");
    return nullptr;
  }
  talos_rt_context *context = handle->owner->context;
  ContextTransaction transaction(context);
  {
    // IEEE 1800-2023 38.36.2: no value writes or events in the read-only
    // (Postponed) synchronization; refuse it as a VPI error rather than
    // failing the scheduler.
    ContextMutexLock lock(context);
    if (context->activeExecRegion == TALOS_RT_REGION_POSTPONED) {
      setError(handle->owner,
               "VPI writes are forbidden in the Postponed region");
      return nullptr;
    }
  }
  uint64_t eventID = UINT64_MAX;
  {
    ManagedExecutionScope managed(context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
      setError(handle->owner, "named event VPI write cannot enter GC scope",
               vpiInternal);
      return nullptr;
    }
    if (!namedEventID(handle, eventID))
      return nullptr;
  }
  {
    ContextMutexLock lock(context);
    if (!prepareVPIMutationUnlocked(handle->owner))
      return nullptr;
  }
  talos_rt_v1_scheduler_event_after(context, eventID, /*nonblocking=*/0,
                                    /*delay=*/0);
  return nullptr;
}

enum class DepositStage { Immediate, Enqueue, Delivery, LeasedDelivery };

// Whether [offset, offset + width) is storage of static root `id` that no other
// root names. A deposit publishes that one handle. The neighbors in the sorted
// layout decide it without visiting unrelated roots.
bool isOnlyRootAt(const talos_rt_context *context, uint32_t id, uint64_t offset,
                  uint64_t width) {
  const auto &ranges = context->nativeStaticStateRanges;
  auto next = std::upper_bound(
      ranges.begin(), ranges.end(), offset,
      [](uint64_t bit, const auto &range) { return bit < range.bitOffset; });
  if (next != ranges.end() && next->bitOffset < offset + width)
    return false;
  if (next == ranges.begin())
    return false;
  auto own = std::prev(next);
  return own->id == id &&
         (own == ranges.begin() || std::prev(own)->prefixEnd <= offset);
}

// Whether publishing a change of [offset, offset + width) reaches every
// consumer while generated code and the runtime share one image.
bool canShareDepositTransitionUnlocked(const talos_rt_context *context,
                                       uint64_t offset, uint64_t width) {
  const auto handle =
      talos_rt_canonical_state_handle_unlocked(context, offset, width);
  uint32_t id = 0;
  int64_t low = 0;
  if (!context->nativeStaticStateRangesValid ||
      !decodeNativeStatic(handle, id, low) ||
      !staticOnlyPublicationEnvironment(context))
    return false;
  const auto *observed = context->observedWriters.get();
  if (!observed && context->signalSubscriptionBuckets.empty())
    return true;
  if (!isOnlyRootAt(context, id, offset, width))
    return false;

  // The deposit compares and publishes the old and the new value itself, so a
  // callback on this storage needs no second image (IEEE 1800-2023 38.36.1,
  // lrm-2023.txt:74042-74048), if the writers of a watched root publish
  // instead of marking it dirty (scoped plan) and none of them has an update
  // staged that would land after the deposit.
  const bool watched = observed && observed->rootUsers.count(id);
  if (watched && (!context->nativeScopedWrite ||
                  talos_rt_owner_revocation_holds_nba_unlocked(context, id)))
    return false;
  if (context->signalSubscriptionBuckets.empty())
    return true;

  const auto *pages = talos_rt_static_signal_bucket_pages(
      context, TALOS_RT_STABLE_HANDLE_STATIC, id);
  if (!pages)
    return talos_rt_transition_unconsumed_unlocked(context, handle);
  if (pages->empty())
    return true;

  // Only the runtime calendar or a watch of this root guarantees the
  // subscription walk after static fanout. Direct waits match the saved
  // change/edge masks and set readiness for later evaluation. They never
  // sample the publication image (IEEE 1800-2023 4.5, 9.4.2,
  // lrm-2023.txt:3797-3802,14752-14784). A value change callback captures the
  // image as the deposit publishes it.
  if (!watched && !(context->nativeSchedulePlan->flags &
                    TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL))
    return false;
  for (const auto &page : *pages)
    for (const auto &entry : *page.bucket) {
      const auto *sub = entry.subscription;
      if (sub && sub->target == SignalSubscription::VPIValueChange &&
          !sub->outsideStaticFanout)
        continue;
      if (!sub || sub->target != SignalSubscription::NativeDirectWait ||
          !sub->waiterToken || !sub->latch || sub->conditional() ||
          sub->outsideStaticFanout || sub->edge > TALOS_RT_WAIT_EDGE_BOTH)
        return false;
    }
  return true;
}

// Whether a deposit to the whole of `storage` is an ordinary store at state
// bit `offset`.
bool plainDepositStorage(talos_rt_context *context,
                         const talos_rt_native_schedule_plan &plan,
                         talos_rt_design_cursor_v1 storage,
                         const talos_rt_design_info_v1 &info,
                         uint64_t &offset) {
  if ((info.kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
       info.kind != TALOS_RT_DESIGN_RECORD_NET) ||
      !(info.capabilities & TALOS_RT_DESIGN_CAP_WRITE) ||
      talos_rt_design_state_offset(context, storage, 0, &offset) !=
          TALOS_RT_OK ||
      offset > plan.state_bit_count ||
      info.bit_width > plan.state_bit_count - offset)
    return false;
  if (info.kind != TALOS_RT_DESIGN_RECORD_NET)
    return true;
  // Even an equal deposit on a connected net can establish a hold
  // (IEEE 1800-2023 38.34, lrm-2023.txt:73592-73595).
  bool connected = false;
  return talos_rt_design_net_is_connected(context, offset,
                                          offset + info.bit_width,
                                          &connected) == TALOS_RT_OK &&
         !connected;
}

// A lease that has ended may have left the images apart. A callback at a region
// boundary is a place to join them, before a deposit asks to share them.
void joinImagesAfterLeaseUnlocked(const VPIState *state) {
  talos_rt_context *context = state->context;
  if (context->nativeStateSharingAllowed && !context->stateValue.shared() &&
      !context->vpiObservationDemand &&
      callbackBoundary(state) != CallbackBoundary::None)
    refreshNativeStaticSpecializationFastUnlocked(context);
}

// Whether a deposit made while the images are apart after a lease, or scheduled
// for such a time, still lets them join afterwards. The lease already made the
// runtime publish from its own image. The deposit takes the current value from
// the generated planes, stores the new one to both images and marks nothing
// dirty (accessStateRange, talos_rt_aot_external_deposit_unlocked), if it is
// an ordinary store to a root of its own and no other write is in flight. Its
// wakeups may still be under way: joining waits for a clean boundary
// (refreshNativeStaticSpecializationFastUnlocked).
bool canDepositApartUnlocked(const VPIState *state,
                             talos_rt_design_cursor_v1 storage,
                             const talos_rt_design_info_v1 &info,
                             DepositStage stage) {
  talos_rt_context *context = state->context;
  const auto *plan = directStateReadPlanUnlocked(context);
  const bool delivery =
      stage == DepositStage::Delivery || stage == DepositStage::LeasedDelivery;
  // A delivery runs at Pre-NBA, outside any callback. The other stages need a
  // callback at a region boundary.
  if (!plan || !context->nativeStateSharingAllowed ||
      (stage != DepositStage::Enqueue && context->stateValue.shared()) ||
      (!delivery && callbackBoundary(state) == CallbackBoundary::None) ||
      context->schedulerStatus != TALOS_RT_OK || state->callbackDepth != 1 ||
      !context->vpiTimeCallbackActive || context->activeNativeProcess ||
      context->nativeScheduleCoordinatorRunning ||
      context->nativeScheduleCoordinatorYielded ||
      vpiNBACaptureHasStagingUnlocked(context) || context->overridesActive() ||
      context->nativeScheduleExternalWritePending ||
      context->nativeScheduleDirtyRootsPresent || context->exactEvents ||
      !context->nativeStaticStateRangesValid ||
      (context->observedWriters && !context->nativeScopedWrite))
    return false;
  uint64_t offset = 0;
  uint32_t id = 0;
  int64_t low = 0;
  return plainDepositStorage(context, *plan, storage, info, offset) &&
         decodeNativeStatic(talos_rt_canonical_state_handle_unlocked(
                                context, offset, info.bit_width),
                            id, low) &&
         isOnlyRootAt(context, id, offset, info.bit_width) &&
         !talos_rt_owner_revocation_holds_nba_unlocked(context, id);
}

// Whether a deposit from a cbStartOfSimulation callback can go to the shared
// image. The callback runs at the "beginning of time zero simulation cycle"
// (IEEE 1800-2023 38.36.3, lrm-2023.txt:74426), after the initial net
// resolution and before the root process is spawned. Until then
// - no process exists: none can be running, waiting, or hold an update or a
//   captured value that the deposit would have to order itself against;
// - so the deposit wakes nothing. Both publishers look for a started process
//   behind a fanout entry (publishStaticFanoutRange), and no subscription but
//   that of a value change callback is there;
// - generated code has not run. It proves a clock's edges, a 2-state copy or a
//   quiet region from the image later, in time slot zero or after it.
// Every process of time zero, one that stores a declaration's initial value
// included, comes after the deposit: it reads the deposited value or
// overwrites it in the one image.
// The deposit stores to one root that is not marked dirty and is no part of
// another, so it leaves nothing for a later import. A value change callback on
// the root needs its writers to publish, as for any shared deposit.
bool canShareInitialDepositUnlocked(const VPIState *state,
                                    const talos_rt_native_schedule_plan &plan,
                                    talos_rt_design_cursor_v1 storage,
                                    const talos_rt_design_info_v1 &info) {
  const talos_rt_context *context = state->context;
  uint64_t offset = 0;
  uint32_t id = 0;
  int64_t low = 0;
  return state->phase == VPIPhase::StartSimulation &&
         state->activeTimeReason == 0 &&
         context->schedulerPreponedTime == UINT64_MAX &&
         context->scheduledProcesses.empty() &&
         staticOnlyPublicationEnvironment(context) &&
         (!context->observedWriters || context->nativeScopedWrite) &&
         plainDepositStorage(state->context, plan, storage, info, offset) &&
         decodeNativeStatic(talos_rt_canonical_state_handle_unlocked(
                                state->context, offset, info.bit_width),
                            id, low) &&
         // The first request for a handle builds the ranges.
         context->nativeStaticStateRangesValid &&
         isOnlyRootAt(context, id, offset, info.bit_width);
}

// Keep an existing shared image. The publisher independently decides whether
// static fanout suffices. Never cache permission across callbacks.
bool canShareDepositUnlocked(const VPIState *state,
                             talos_rt_design_cursor_v1 storage,
                             const talos_rt_design_info_v1 &info,
                             const uint64_t *value, const uint64_t *unknown,
                             DepositStage stage) {
  if (stage == DepositStage::LeasedDelivery)
    return false;
  talos_rt_context *context = state->context;
  const auto *plan = directStateReadPlanUnlocked(context);
  if (!plan || !context->nativeStateSharingAllowed ||
      !context->stateValue.shared() || !context->stateUnknown.shared() ||
      context->schedulerStatus != TALOS_RT_OK || state->callbackDepth != 1 ||
      context->activeNativeProcess ||
      context->nativeScheduleCoordinatorRunning ||
      vpiNBACaptureHasStagingUnlocked(context) || context->overridesActive() ||
      !nativeAOTUpdatesReconciled(context) ||
      (context->exactEvents && !context->exactEvents->snapshots.empty()))
    return false;
  if (stage == DepositStage::Immediate &&
      canShareInitialDepositUnlocked(state, *plan, storage, info))
    return true;
  const auto boundary = callbackBoundary(state);
  if (!context->vpiTimeCallbackActive ||
      (stage == DepositStage::Immediate && boundary == CallbackBoundary::None))
    return false;

  uint64_t offset = 0;
  if (!plainDepositStorage(context, *plan, storage, info, offset))
    return false;
  // Both periodic loops record detached sources before reserving an
  // edge. An empty inventory rules out a reservation for this immediate
  // Pre-Active write only. Enqueue publishes nothing and delivery checks
  // again at Pre-NBA. Keep the yielded-coordinator guard at both points:
  // a yield can retain staged updates. While a clock is watched the runtime
  // publishes its edges one at a time (clockHandoff) and reserves none.
  const bool preActive = stage == DepositStage::Immediate &&
                         boundary == CallbackBoundary::PreActive;
  if (!context->nativeScheduleCoordinatorYielded &&
      (!preActive || context->nativePeriodicClockActorSlots.empty()) &&
      canUseIndexedExternalAOTFanout(context) &&
      canShareDepositTransitionUnlocked(context, offset, info.bit_width))
    return true;
  // Equal planes produce no transition even for a watched object. Still
  // enqueue the event and check again at delivery (IEEE 1800-2023 9.4.2,
  // 38.34, lrm-2023.txt:14752-14760,73558-73565).
  for (uint64_t bit = 0; bit < info.bit_width; bit += 64) {
    const uint64_t width = std::min<uint64_t>(64, info.bit_width - bit);
    if (loadPackedBits(context->stateValue, offset + bit, width) !=
            value[bit / 64] ||
        loadPackedBits(context->stateUnknown, offset + bit, width) !=
            unknown[bit / 64])
      return false;
  }
  return true;
}

void sharedPutMismatch(const talos_rt_context *context, const char *what,
                       uint64_t offset) {
  std::fprintf(stderr,
               "talos: internal error: %s at time %" PRIu64
               " differs from the shared state image, state bit %" PRIu64 "\n",
               what, context->schedulerTime, offset);
  std::abort();
}

// TALOS_RT_VERIFY_SHARED_PUTS, for tests: stand-in for the image a put did not
// split off. Checked as a time or synchronization callback starts, when the
// slot's generated code before it has run, and at the end of simulation. The
// shared image must hold the value last published for each watched span, else
// a store went unpublished, and the value of each put to a variable that no
// generated code writes, else a late store undid it.
void verifySharedPuts(VPIState *state) {
  talos_rt_context *context = state->context;
  ContextMutexLock lock(context);
  if (!context->stateValue.shared() || context->overridesActive()) {
    state->sharedPuts.clear();
    return;
  }
  auto holds = [&](uint64_t offset, uint64_t width, const uint64_t *value,
                   const uint64_t *unknown) {
    for (uint64_t bit = 0; bit < width; bit += 64) {
      const uint64_t count = std::min<uint64_t>(64, width - bit);
      if (loadPackedBits(context->stateValue, offset + bit, count) !=
              value[bit / 64] ||
          (!context->twoState() &&
           loadPackedBits(context->stateUnknown, offset + bit, count) !=
               unknown[bit / 64]))
        return false;
    }
    return true;
  };
  for (const auto &[alias, root] : state->valueChangeRoots) {
    if (!root || !root->registrations)
      continue;
    const uint64_t width = root->spanEnd - root->spanStart;
    const uint64_t *value = &root->value, *unknown = &root->unknown;
    if (width > 64) {
      value = root->wide.data();
      unknown = value + (width + 63) / 64;
    }
    if (!holds(root->offset + root->spanStart, width, value, unknown))
      sharedPutMismatch(context, "the published value of a watched object",
                        root->offset);
  }
  // Each entry holds the bit width, the value and the unknown bits.
  for (const auto &[offset, put] : state->sharedPuts) {
    const uint64_t *value = put.data() + 1;
    if (!holds(offset, put[0], value, value + (put[0] + 63) / 64))
      sharedPutMismatch(context, "the value of a VPI put", offset);
  }
}

// Whether generated code may store into [offset, offset + width).
bool generatedCodeMayWrite(const talos_rt_context *context, uint64_t offset,
                           uint64_t width) {
  const auto *scope = context->nativeScopedWrite.get();
  if (!scope || !scope->unscopedActors.empty())
    return true;
  for (const auto &range : context->nativeStaticStateRanges) {
    if (range.bitOffset >= offset + width || range.bitEnd <= offset)
      continue;
    auto actors = scope->rootDependentActors.find(range.id);
    if (actors == scope->rootDependentActors.end())
      continue;
    for (uint32_t slot : actors->second) {
      auto [row, end] = context->nativeScheduleActorRootRanges[slot];
      for (; row != end; ++row)
        if (context->nativeScheduleActorRoots[row].static_state == range.id &&
            (context->nativeScheduleActorRoots[row].flags &
             TALOS_RT_STATIC_ROOT_WRITE))
          return true;
    }
  }
  return false;
}

// Checks the image right after a put that kept it shared, and notes the value
// for later checks. Any other write to the bits ends the older notes.
void noteSharedPut(VPIState *state, talos_rt_design_cursor_v1 storage,
                   const talos_rt_design_info_v1 &info, const uint64_t *value,
                   const uint64_t *unknown, bool shared) {
  talos_rt_context *context = state->context;
  uint64_t offset = 0;
  if (talos_rt_design_state_offset(context, storage, 0, &offset) != TALOS_RT_OK)
    return;
  bool written;
  {
    ContextMutexLock lock(context);
    for (auto it = state->sharedPuts.begin(); it != state->sharedPuts.end();)
      it = it->first < offset + info.bit_width &&
                   offset < it->first + it->second[0]
               ? state->sharedPuts.erase(it)
               : std::next(it);
    if (!shared)
      return;
    const size_t limbs = static_cast<size_t>((info.bit_width + 63) / 64);
    std::vector<uint64_t> put{info.bit_width};
    put.insert(put.end(), value, value + limbs);
    put.insert(put.end(), unknown, unknown + limbs);
    state->sharedPuts.emplace(offset, std::move(put));
    written = generatedCodeMayWrite(context, offset, info.bit_width);
  }
  verifySharedPuts(state);
  if (written)
    state->sharedPuts.erase(offset);
  state->verifySharedPuts = verifySharedPuts;
}

// The vpiNoDelay or vpiForceFlag write of a decoded value to a variable, net
// or selection. A scheduled put lands through this same write.
void writeDecodedValue(__vpiHandle *handle, talos_rt_design_cursor_v1 storage,
                       const talos_rt_design_info_v1 &info, bool selection,
                       uint64_t selectionOffset, const uint64_t *value,
                       const uint64_t *unknown, PLI_INT32 flags,
                       DepositStage stage) {
  if (selection && flags != vpiForceFlag) {
    // Packed selections still watch every driver of the containing word.
    std::optional<VPINetWord> word;
    const auto &steps = handle->selectionSteps;
    for (auto it = steps.rbegin(); it != steps.rend(); ++it)
      if (it->arrayDimension && !it->packed) {
        word = VPINetWord{it->bitOffset, it->bitWidth};
        break;
      }
    writeSelection(handle->owner, storage, selectionOffset, value, unknown,
                   info.bit_width, DesignWritePropagation::Notify, word);
    return;
  }
  talos_rt_context *context = handle->owner->context;
  ContextTransaction transaction(context);
  bool sharedDeposit;
  {
    ContextMutexLock lock(context);
    joinImagesAfterLeaseUnlocked(handle->owner);
    sharedDeposit = flags == vpiNoDelay &&
                    canShareDepositUnlocked(handle->owner, storage, info, value,
                                            unknown, stage);
    if (!sharedDeposit &&
        !(flags == vpiNoDelay &&
          canDepositApartUnlocked(handle->owner, storage, info, stage)) &&
        !prepareVPIMutationUnlocked(handle->owner))
      return;
  }
  talos_rt_status status;
  if (flags != vpiForceFlag)
    status = talos_rt_v1_design_write(context, storage, value, unknown,
                                      info.bit_width);
  else if (selection)
    status = talos_rt_force_design_slice(context, storage, selectionOffset,
                                         info.bit_width, value, unknown);
  else
    status = talos_rt_v1_design_force(context, storage, value, unknown,
                                      info.bit_width);
  if (status != TALOS_RT_OK && flags == vpiForceFlag)
    setError(handle->owner, "VPI force failed");
  else if (status != TALOS_RT_OK)
    reportWriteFailure(handle->owner, info, status);
  if (handle->owner->noteSharedPuts && status == TALOS_RT_OK &&
      flags == vpiNoDelay)
    noteSharedPut(handle->owner, storage, info, value, unknown, sharedDeposit);
}

void writeStringValue(__vpiHandle *handle, talos_rt_design_cursor_v1 storage,
                      const talos_rt_design_info_v1 &info,
                      uint64_t bitOffset, std::string_view bytes) {
  talos_rt_context *context = handle->owner->context;
  ContextTransaction transaction(context);
  ManagedExecutionScope managed(context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(handle->owner, "managed string VPI write cannot enter GC scope",
             vpiInternal);
    return;
  }
  talos_rt_string_v1 value = 0;
  ScopedManagedWordRoot root(managed.getLane(), &value);
  talos_rt_status status = root.getStatus();
  if (status == TALOS_RT_OK)
    status = talos_rt_v1_string_create(managed.getLane(), bytes.data(),
                                       bytes.size(), &value);
  if (status == TALOS_RT_OK) {
    {
      ContextMutexLock lock(context);
      if (!prepareVPIMutationUnlocked(handle->owner))
        return;
    }
    status = talos_rt_write_design_string(context, storage, bitOffset, value);
  }
  if (status != TALOS_RT_OK)
    reportWriteFailure(handle->owner, info, status);
}

// The time slot of a put with a delay mode: now plus the delay in `time`.
// IEEE 1800-2023 38.34: "The delay time before the value is set shall be
// stored in an s_vpi_time structure". A vpiSimTime delay counts simulation
// time units; "For vpiScaledRealTime, the indicated time shall be in the
// timescale associated with the object."
bool scheduledPutDueTime(__vpiHandle *handle, const s_vpi_time *time,
                         uint64_t &dueTime) {
  VPIState *state = handle->owner;
  if (!time || (time->type != vpiSimTime && time->type != vpiScaledRealTime)) {
    setError(state, "a VPI write with a delay mode needs a simulation or "
                    "scaled real time delay");
    return false;
  }
  uint64_t delay = (uint64_t{time->high} << 32) | time->low;
  if (time->type == vpiScaledRealTime) {
    if (!std::isfinite(time->real) || time->real < 0) {
      setError(state, "VPI write delay is outside simulation time range");
      return false;
    }
    int32_t precision = 0;
    if (!globalTimeExponent(state, precision))
      return false;
    auto scope = timeScopeFor(handle);
    if (!scope) {
      setError(state, "VPI object timescale metadata is unavailable",
               vpiNotice);
      return false;
    }
    long double ticks = std::round(
        static_cast<long double>(time->real) *
        std::pow(10.0L, static_cast<long double>(scope->timeUnit) - precision));
    // Comparing against 2^64 avoids an overflowing conversion where long
    // double has only double precision.
    if (!std::isfinite(ticks) || ticks < 0 || ticks >= std::ldexp(1.0L, 64)) {
      setError(state, "VPI write delay is outside simulation time range");
      return false;
    }
    delay = static_cast<uint64_t>(ticks);
  }
  if (delay > UINT64_MAX - state->context->schedulerTime) {
    setError(state, "VPI write delay overflows simulation time");
    return false;
  }
  // 4.4.2.9: once the Postponed region is reached, "it is illegal to write
  // values to any net or variable or to schedule an event in any previous
  // region within the current time slot". An event in a later time slot is
  // allowed, as registering a later callback from a read-only callback is
  // (vpi_register_cb).
  if (!delay && state->activeTimeReason == cbReadOnlySynch) {
    setError(state, "VPI writes are forbidden in the Postponed region");
    return false;
  }
  dueTime = state->context->schedulerTime + delay;
  return true;
}

/// Removes the pending put `found` from the event queue and returns it.
std::map<uint64_t, VPIScheduledPut>::node_type
takeScheduledPut(VPIState *state,
                 std::map<uint64_t, VPIScheduledPut>::iterator found) {
  const uint64_t id = found->first;
  const VPIScheduledPut &put = found->second;
  state->scheduledPutQueue.erase({put.dueTime, id});
  state->scheduledPutTargets.erase({put.target, put.dueTime, id});
  state->leasedScheduledPuts -= put.leased;
  return state->scheduledPuts.extract(found);
}

void eraseScheduledPut(VPIState *state, uint64_t id) {
  auto found = state->scheduledPuts.find(id);
  if (found != state->scheduledPuts.end())
    takeScheduledPut(state, found);
}

bool scheduledPutNeedsLease(const VPIState *state, uint64_t dueTime) {
  return dueTime != state->context->schedulerTime ||
         callbackBoundary(state) == CallbackBoundary::None;
}

// Holds the observation demand while any pending put needs it
// (scheduledPutNeedsLease). A run with no such put pays nothing.
void updateScheduledPutDemand(VPIState *state) {
  const bool pending = state->leasedScheduledPuts != 0;
  if (pending == state->scheduledPutDemand)
    return;
  state->scheduledPutDemand = pending;
  if (pending)
    acquireObservationDemand(state, cbNBASynch);
  else
    releaseObservationDemand(state, cbNBASynch);
}

vpiHandle makeScheduledEventHandle(VPIState *state, uint64_t id) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::ScheduledEvent;
    handle->cursor.offset = id;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI scheduled event handle", vpiSystem);
    return nullptr;
  }
}

// Schedules `put` with delay mode `mode` (IEEE 1800-2023 38.34) and returns
// its vpiSchedEvent handle if `returnEvent`. "If the flags argument also has
// the bit mask vpiReturnEvent, vpi_put_value() shall return a handle of type
// vpiSchedEvent to the newly scheduled event, provided there is some form of
// a delay and an event is scheduled": every delay mode schedules an event,
// including one with a zero delay, which lands in the current time slot.
talos_rt_status applyScheduledPuts(VPIState *state, uint64_t before);

// Resolve storage only when a pending continuous event could overlap.
static bool cancelOverlappingContinuousUpdates(VPIState *state, PLI_INT32 mode,
                                               uint64_t id) {
  auto *context = state->context;
  if (mode == vpiPureTransportDelay ||
      (context->continuousAssignments.empty() &&
       !context->proceduralSpecifyPaths))
    return true;
  const auto &put = state->scheduledPuts.at(id);
  const bool net = put.info.kind == TALOS_RT_DESIGN_RECORD_NET;
  if (put.target.namedEvent ||
      (!net && put.info.kind != TALOS_RT_DESIGN_RECORD_STORAGE))
    return true;
  uint64_t start;
  if (talos_rt_design_state_offset(context, put.storage, put.target.bitOffset,
                                   &start) != TALOS_RT_OK) {
    setError(state, "invalid VPI scheduled storage target", vpiInternal);
    return false;
  }
  auto after = mode == vpiInertialDelay ? std::nullopt
                                        : std::optional<uint64_t>(put.dueTime);
  if (net) {
    if (cancelNetPathTarget(context, start, put.target.bitWidth, after))
      return true;
    setError(state, "invalid VPI scheduled net target", vpiInternal);
    return false;
  }
  context->cancelContinuousTarget(start, put.target.bitWidth, after);
  context->cancelProceduralTarget(start, put.target.bitWidth, after);
  return true;
}

vpiHandle schedulePut(VPIState *state, PLI_INT32 mode, VPIScheduledPut put,
                      bool returnEvent) {
  // The callback identifier space, so that the ID also orders the event
  // against callbacks (talos_rt_vpi_dispatch_sync_callbacks_unlocked).
  if (state->nextCallbackId == std::numeric_limits<uint64_t>::max()) {
    setError(state, "VPI callback identifier space is exhausted", vpiSystem);
    return nullptr;
  }
  const uint64_t id = state->nextCallbackId++;
  const auto &target = put.target;
  const uint64_t dueTime = put.dueTime;
  const bool leased = scheduledPutNeedsLease(state, dueTime);
  put.leased = leased;
  // Made first: a failed put changes nothing, not even by removing events.
  vpiHandle event = nullptr;
  if (returnEvent && !(event = makeScheduledEventHandle(state, id)))
    return nullptr;
  bool scheduled = false;
  {
    ContextMutexLock lock(state->context);
    TALOS_RT_TRY {
      // vpiInertialDelay: "All scheduled events on the object shall be
      // removed before this event is scheduled." vpiTransportDelay: "All
      // events on the object scheduled for times later than this event shall
      // be removed (modified transport delay)." vpiPureTransportDelay: "No
      // events on the object shall be removed (transport delay)."
      std::vector<uint64_t> removed;
      if (mode != vpiPureTransportDelay) {
        auto &targets = state->scheduledPutTargets;
        auto entry = mode == vpiInertialDelay
                         ? targets.lower_bound({target, 0, 0})
                         : targets.upper_bound({target, dueTime, UINT64_MAX});
        for (; entry != targets.end() && !(target < std::get<0>(*entry));
             ++entry)
          removed.push_back(std::get<2>(*entry));
      }
      // A same-slot boundary event owns its decoded payload and holds no
      // plane pointer. Recheck at landing since earlier events can acquire
      // a lease or an override.
      // One that takes a lease, or finds the images apart after one, still
      // lets them join later.
      joinImagesAfterLeaseUnlocked(state);
      const bool sharedDeposit =
          !target.selection && !target.namedEvent && !put.stringValue &&
          (leased || !state->context->stateValue.shared()
               ? canDepositApartUnlocked(state, put.storage, put.info,
                                         DepositStage::Enqueue)
               : canShareDepositUnlocked(state, put.storage, put.info,
                                         put.value.data(), put.unknown.data(),
                                         DepositStage::Enqueue));
      const auto &queued =
          state->scheduledPuts.emplace(id, std::move(put)).first->second;
      state->leasedScheduledPuts += leased;
      state->scheduledPutQueue.emplace(dueTime, id);
      state->scheduledPutTargets.emplace(queued.target, dueTime, id);
      // On failure retain the older events and the existing deadline.
      if ((!sharedDeposit && !prepareVPIMutationUnlocked(state)) ||
          (!state->context->scheduledInertialPathNBAs.empty() &&
           !cancelOverlappingContinuousUpdates(state, mode, id))) {
        eraseScheduledPut(state, id);
        if (event)
          state->handles.erase(reinterpret_cast<uintptr_t>(event));
        return nullptr;
      }
      // Removed once nothing can fail.
      for (uint64_t earlier : removed)
        eraseScheduledPut(state, earlier);
      state->landScheduledPuts = applyScheduledPuts;
      scheduled = true;
    }
    TALOS_RT_CATCH_ALL { eraseScheduledPut(state, id); }
    refreshSyncCallbackDeadline(state);
  }
  updateScheduledPutDemand(state);
  if (!scheduled) {
    if (event)
      state->handles.erase(reinterpret_cast<uintptr_t>(event));
    setError(state, "VPI scheduled event queue is out of memory", vpiSystem);
    return nullptr;
  }
  return event;
}

// IEEE 1800-2023 38.34: "A scheduled event can be cancelled by calling
// vpi_put_value() with obj set to the vpiSchedEvent handle and flags set to
// vpiCancelEvent. ... It shall not be an error to cancel an event that has
// already occurred. ... If an event is cancelled, it shall simply be removed
// from the event queue. Any effects that were caused by scheduling the event
// shall remain in effect (e.g., events that were cancelled due to inertial
// delay). Cancelling an event shall also free the handle to that event."
void cancelScheduledPut(vpiHandle opaque) {
  __vpiHandle *event = validate(opaque, VPIHandleKind::ScheduledEvent);
  if (!event)
    return;
  VPIState *state = event->owner;
  {
    ContextMutexLock lock(state->context);
    eraseScheduledPut(state, event->cursor.offset);
    refreshSyncCallbackDeadline(state);
  }
  updateScheduledPutDemand(state);
  state->handles.erase(reinterpret_cast<uintptr_t>(opaque));
}

// Lands the puts due in this time slot that were scheduled before callback
// (or event) ID `before`, in schedule order. A scheduled put lands like a
// nonblocking assignment, in the NBA region of its time slot (4.4.2.4, 4.5),
// where the Pre-NBA callbacks run: callbacks and puts take turns in the
// order they were registered and scheduled
// (talos_rt_vpi_dispatch_sync_callbacks_unlocked). The puts land as a batch
// of their own: processes they wake run once the batch is done (events in
// the Active region "can be processed in any order", 4.4.2.2). A zero-delay
// put made once the time slot's NBA updates are done (from a value-change
// callback they caused, or from a cbAtEndOfSimTime callback in
// Pre-Postponed) is due at once, so the time slot iterates again as for any
// new NBA event (4.5: "while (any region in [Active ... Pre-Postponed] is
// nonempty)").
//
// One difference from a nonblocking assignment remains. 4.6 b: "NBAs shall
// be performed in the order the statements were executed (see 10.4.2)", but
// a zero-delay put made before the design's nonblocking assignments pending
// in its time slot are performed lands before them, because the Pre-NBA
// stage precedes the design's NBA updates: one made in the Active region
// (from a callback such as cbValueChange, or from an imported task) or in
// Pre-NBA (from cbNBASynch). A put from cbReadWriteSynch, which runs in
// Post-NBA (syncCallbackStage), is made after those updates and lands on the
// next pass through the NBA region, after them, as 4.6 b orders it.
//
// Each lands exactly as the vpiNoDelay put of its value would at this point,
// made from a callback: the same write, net hold, force masks, publications,
// wakeups and error reporting. An event stays scheduled until it lands, so a
// callback that runs inside the batch (cbPLIError) can still cancel or remove
// a later one.
talos_rt_status applyScheduledPuts(VPIState *state, uint64_t before) {
  talos_rt_context *context = state->context;
  std::vector<uint64_t> due;
  TALOS_RT_TRY {
    for (const auto &[dueTime, id] : state->scheduledPutQueue) {
      if (dueTime > context->schedulerTime)
        break;
      if (id < before)
        due.push_back(id);
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI scheduled events", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  ++state->callbackDepth;
  context->vpiTimeCallbackActive = true;
  {
    ManagedRunHoldPause pause;
    for (uint64_t id : due) {
      auto found = state->scheduledPuts.find(id);
      if (found == state->scheduledPuts.end())
        continue;
      auto node = takeScheduledPut(state, found);
      VPIScheduledPut &put = node.mapped();
      refreshSyncCallbackDeadline(state);
      // Errors are reported as for the application's own put.
      VPICallScope vpiCallScope;
      if (put.target.namedEvent)
        (void)triggerNamedEvent(&put.object, vpiNoDelay);
      else if (put.stringValue)
        writeStringValue(&put.object, put.storage, put.info,
                         put.target.bitOffset, *put.stringValue);
      else
        writeDecodedValue(&put.object, put.storage, put.info,
                          put.target.selection, put.target.bitOffset,
                          put.value.data(), put.unknown.data(), vpiNoDelay,
                          put.leased ? DepositStage::LeasedDelivery
                                     : DepositStage::Delivery);
      if (context->destroyPending ||
          context->schedulerFinishRequested.load(std::memory_order_relaxed))
        break;
    }
  }
  context->vpiTimeCallbackActive = false;
  runPendingReset(state);
  --state->callbackDepth;
  updateScheduledPutDemand(state);
  return TALOS_RT_OK;
}

} // namespace

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_put_value(vpiHandle opaque,
                                                    p_vpi_value source,
                                                    p_vpi_time time,
                                                    PLI_INT32 flags) {
  VPICallScope vpiCallScope;
  if (rejectCompiletfMutation(
          currentState(),
          "vpi_put_value is not available while compiletf runs, before "
          "cbEndOfCompile"))
    return nullptr;
  // IEEE 1800-2023 38.34: vpiReturnEvent asks for the event a delay mode
  // schedules; "If the bit mask is not used, or if no delay is used, or if an
  // event is not scheduled, the return value shall be NULL."
  const bool returnEvent = (flags & vpiReturnEvent) != 0;
  flags &= ~vpiReturnEvent;
  if (flags == vpiCancelEvent) {
    cancelScheduledPut(opaque);
    return nullptr;
  }
  __vpiHandle *handle = validate(opaque);
  if (!handle)
    return nullptr;
  const bool delayed = flags == vpiInertialDelay ||
                       flags == vpiTransportDelay ||
                       flags == vpiPureTransportDelay;
  if (!delayed && flags != vpiNoDelay && flags != vpiForceFlag &&
      flags != vpiReleaseFlag) {
    setError(handle->owner, "unknown vpi_put_value flags");
    return nullptr;
  }
  if (!allowProtectedSource(handle, "vpi_put_value") ||
      rejectUnavailableVariableValue(handle))
    return nullptr;
  // A ref obj has the value of the object that it refers to (IEEE 1800-2023
  // 37.15 detail 1), so a write is one to that object.
  vpiHandle written = nullptr;
  VPIExpressionInfo element{};
  if (vpiTypeForHandle(handle) == vpiRefObj) {
    written = vpi_handle(vpiActual, opaque);
  } else if (isElementSelection(handle, &element)) {
    // The indices are those at the time of the put. An invalid one selects
    // nothing to write (7.4.5).
    written = selectedElement(handle, element);
    if (!written) {
      setError(handle->owner, "VPI select has no writable span", vpiNotice);
      return nullptr;
    }
  }
  if (written) {
    vpiHandle event = vpi_put_value(written, source, time,
                                    flags | (returnEvent ? vpiReturnEvent : 0));
    // Not vpi_release_handle, which would clear the error of the put.
    handle->owner->handles.erase(reinterpret_cast<uintptr_t>(written));
    return event;
  }
  talos_rt_design_info_v1 localInfo{};
  if (frameLocalInfo(handle, localInfo)) {
    setError(handle->owner, "automatic frame variable writes are unavailable",
             vpiNotice);
    return nullptr;
  }
  if (handle->form == VPIObjectForm::SnapshotValue) {
    setError(handle->owner, "mailbox message snapshots are read-only",
             vpiNotice);
    return nullptr;
  }
  talos_rt_context *context = handle->owner->context;
  if (!context->execution ||
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_WRITE) == 0) {
    setError(handle->owner, "VPI mutation requires --vpi=full");
    return nullptr;
  }
  // A put with a delay mode may target a later time slot
  // (scheduledPutDueTime).
  if (!delayed && handle->owner->activeTimeReason == cbReadOnlySynch) {
    setError(handle->owner, "VPI writes are forbidden in the Postponed region");
    return nullptr;
  }
  VPIClassMemberBinding member{};
  bool classMember = talos_rt_cached_vpi_class_member(context, handle->cursor,
                                                      &member) == TALOS_RT_OK;
  if (handle->classDefinitionOrigin ||
      (classMember &&
       (member.isMethod || (!member.isStatic && !handle->dynamicObject)))) {
    setError(handle->owner, "class member has no writable actual", vpiNotice);
    return nullptr;
  }
  const PLI_INT32 writtenType = vpiTypeForHandle(handle);
  if (writtenType == vpiNamedEvent && delayed) {
    // A class object's event field could be reclaimed before the toggle.
    if (handle->dynamicObject) {
      setError(handle->owner,
               "a class object's named event takes vpiNoDelay puts only",
               vpiNotice);
      return nullptr;
    }
    VPIScheduledPut put;
    if (!scheduledPutDueTime(handle, time, put.dueTime))
      return nullptr;
    put.target.storage = handle->cursor.offset;
    put.target.namedEvent = true;
    TALOS_RT_TRY { put.object = *handle; }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI scheduled event is out of memory",
               vpiSystem);
      return nullptr;
    }
    return schedulePut(handle->owner, flags, std::move(put), returnEvent);
  }
  if (writtenType == vpiNamedEvent)
    return triggerNamedEvent(handle, flags);
  // IEEE 1800-2023 37.17 detail 11, 37.26 detail 1: an object without a value
  // property cannot be written any more than read. Whole dynamic arrays,
  // queues, associative arrays and class variables are such objects; their
  // storage holds a managed reference that a value must never overwrite.
  const auto *policy =
      talos::reflection::findVPIValuePolicy(static_cast<uint32_t>(writtenType));
  if (writtenType == vpiUndefined || !policy) {
    setError(handle->owner, "vpi_put_value is not defined for this VPI object",
             vpiNotice);
    return nullptr;
  }
  VPIExpressionInfo selectionExpression{};
  const bool sourceSelection = isSourceSelection(handle, &selectionExpression);
  const bool selection =
      handle->form == VPIObjectForm::Indexed || sourceSelection;
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info) || info.kind == TALOS_RT_DESIGN_RECORD_DRIVER) {
    setError(handle->owner, "VPI driver writes are not supported");
    return nullptr;
  }
  // VPI force and release use the procedural target rules (IEEE 1800-2023
  // 38.34, lrm-2023.txt:73601-73603,73617-73618). A selected target must
  // be a constant bit or part select of a vector net or a word of a net
  // array (10.6.2, lrm-2023.txt:16466-16468).
  const bool forceOrRelease = flags == vpiForceFlag || flags == vpiReleaseFlag;
  constexpr const char *forceSelectionNotice =
      "VPI force and release of selections require a constant net select "
      "(IEEE 1800-2023 10.6.2, 38.34)";
  if (forceOrRelease &&
      (writtenType == vpiVarSelect ||
       (sourceSelection && !selectionExpression.constantSelect) ||
       (selection && (classMember || handle->dynamicObject)) ||
       (info.kind == TALOS_RT_DESIGN_RECORD_STORAGE &&
        (selection || isIndexedArrayMember(handle))))) {
    setError(handle->owner, forceSelectionNotice, vpiNotice);
    return nullptr;
  }
  if (selection && (classMember || handle->dynamicObject)) {
    setError(handle->owner,
             "writes to a selection of a class member are not supported",
             vpiNotice);
    return nullptr;
  }
  if (selection && selectsTaggedUnionMember(handle)) {
    setError(handle->owner, "writes to a tagged union member are not supported",
             vpiNotice);
    return nullptr;
  }
  talos_rt_design_type_info_v1 writtenShape{};
  const bool hasWrittenShape =
      info.type_offset != 0 &&
      talos_rt_cached_design_type_info(context, {info.type_offset},
                                       &writtenShape) == TALOS_RT_OK;
  if (hasWrittenShape && isWholeUnpackedAggregate(writtenShape)) {
    setError(handle->owner,
             "vpi_put_value is not defined for a whole unpacked aggregate",
             vpiNotice);
    return nullptr;
  }
  auto storage =
      classMember && member.isStatic ? member.backingStorage : handle->cursor;
  uint64_t selectionOffset = selection ? handle->selectionBitOffset : 0;
  if (selection) {
    // Indexed object handles already carry their root and offset. Expression
    // handles carry the select recipe; resolve its indices at put time.
    VPISelectedSpan span{};
    if (sourceSelection) {
      VPIValueSource expression{};
      if (!valueSourceFor(handle, *policy, expression) ||
          selectedObjectSpan(handle, expression, info.bit_width,
                             /*forwardScalarConcat=*/false,
                             span) != TALOS_RT_OK) {
        setError(handle->owner, "VPI select has no writable span", vpiNotice);
        return nullptr;
      }
      storage = span.cursor;
      selectionOffset = span.offset;
    } else if (talos_rt_cached_design_info(context, storage, &span.info) !=
               TALOS_RT_OK) {
      setError(handle->owner, "VPI select has no writable root", vpiNotice);
      return nullptr;
    }
    if (forceOrRelease &&
        (span.info.kind != TALOS_RT_DESIGN_RECORD_NET ||
         std::any_of(handle->selectionSteps.begin(), handle->selectionSteps.end(),
                     [](const VPISelectionStep &step) {
                       return step.memberSelection;
                     }))) {
      setError(handle->owner, forceSelectionNotice, vpiNotice);
      return nullptr;
    }
    if (!(span.info.capabilities & TALOS_RT_DESIGN_CAP_WRITE)) {
      reportWriteFailure(handle->owner, span.info, TALOS_RT_PERMISSION_DENIED);
      return nullptr;
    }
    // IEEE 1800-2023 38.34 (lrm-2023.txt:73554-73556).
    VPIFixedPropertyValue netType{};
    if (span.info.kind == TALOS_RT_DESIGN_RECORD_NET &&
        talos_rt_cached_vpi_fixed_property(context, storage, vpiNetType,
                                           &netType) == TALOS_RT_OK &&
        netType.payload == vpiNettypeNet) {
      setError(handle->owner, "VPI cannot write a select of a user-defined net",
               vpiNotice);
      return nullptr;
    }
  }
  if (info.capabilities & TALOS_RT_DESIGN_CAP_UNSTORED_VARIABLE &&
      info.kind == TALOS_RT_DESIGN_RECORD_STORAGE) {
    reportWriteFailure(handle->owner, info, TALOS_RT_PERMISSION_DENIED);
    return nullptr;
  }
  if (writtenType == vpiStringVar) {
    if ((classMember && !member.isStatic) ||
        std::any_of(handle->selectionSteps.begin(),
                    handle->selectionSteps.end(),
                    [](const VPISelectionStep &step) {
                      return step.managedContainer;
                    })) {
      setError(handle->owner,
               "VPI string writes require a statically backed variable",
               vpiNotice);
      return nullptr;
    }
    if (!delayed && flags != vpiNoDelay) {
      setError(handle->owner, "VPI string force and release are unsupported",
               vpiNotice);
      return nullptr;
    }
    if (!source || source->format != vpiStringVal || !source->value.str) {
      setError(handle->owner, "VPI string writes require a vpiStringVal value");
      return nullptr;
    }
    if (!delayed) {
      writeStringValue(handle, storage, info, selectionOffset,
                       source->value.str);
      return nullptr;
    }
    VPIScheduledPut put;
    if (!scheduledPutDueTime(handle, time, put.dueTime))
      return nullptr;
    put.target.storage = storage.offset;
    put.target.selection = selection;
    put.target.bitOffset = selectionOffset;
    put.target.bitWidth = info.bit_width;
    put.storage = storage;
    put.info = info;
    TALOS_RT_TRY {
      put.object = *handle;
      put.stringValue.emplace(source->value.str);
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI scheduled event is out of memory", vpiSystem);
      return nullptr;
    }
    return schedulePut(handle->owner, flags, std::move(put), returnEvent);
  }
  if (classMember && !member.isStatic && flags != vpiNoDelay) {
    setError(handle->owner, "class member writes require vpiNoDelay",
             vpiNotice);
    return nullptr;
  }
  if (flags == vpiReleaseFlag) {
    ContextTransaction transaction(context);
    {
      ContextMutexLock lock(context);
      if (!prepareVPIMutationUnlocked(handle->owner))
        return nullptr;
    }
    auto status = selection ? talos_rt_release_design_slice(context, storage,
                                                            selectionOffset,
                                                            info.bit_width)
                            : talos_rt_v1_design_release(context, storage);
    if (status != TALOS_RT_OK)
      setError(handle->owner, "VPI release failed");
    else if (source)
      // IEEE 1800-2023 38.34: release returns the object's resolved value.
      vpi_get_value(opaque, source);
    return nullptr;
  }
  uint64_t dueTime = 0;
  if (delayed && !scheduledPutDueTime(handle, time, dueTime))
    return nullptr;
  // A pooled pair reuses its capacity: no allocation per write.
  struct WriteScratchLease {
    VPIState *state;
    size_t index;
    ~WriteScratchLease() { --state->writeValueScratchInUse; }
  };
  VPIState *writer = handle->owner;
  TALOS_RT_TRY {
    if (writer->writeValueScratchInUse == writer->writeValueScratch.size())
      writer->writeValueScratch.emplace_back();
  }
  TALOS_RT_CATCH_ALL {
    setError(writer, "VPI write buffer is out of memory", vpiSystem);
    return nullptr;
  }
  WriteScratchLease scratchLease{writer, writer->writeValueScratchInUse++};
  std::vector<uint64_t> &value =
      writer->writeValueScratch[scratchLease.index].first;
  std::vector<uint64_t> &unknown =
      writer->writeValueScratch[scratchLease.index].second;
  if (!decodeValue(handle, source, info.bit_width, writtenType, value, unknown))
    return nullptr;
  // IEEE 1800-2023 6.11.2: a value converted to 2-state has its unknown and
  // high-impedance bits converted to 0. That holds for a 2-state object (or a
  // 2-state element or member inside a 4-state variable) and, since declared
  // VPI types keep their four-state identity in --two-state, for every write
  // into a two-state run's value-only storage.
  if (context->twoState() ||
      (hasWrittenShape &&
       (writtenShape.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) == 0))
    for (size_t word = 0; word != value.size(); ++word) {
      value[word] &= ~unknown[word];
      unknown[word] = 0;
    }
  if (classMember && !member.isStatic) {
    ContextTransaction transaction(context);
    ManagedExecutionScope managed(context);
    ManagedObjectLease lease;
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane() ||
        talos_rt_managed_object_acquire(
            managed.getLane(), handle->dynamicObject, TALOS_RT_MANAGED_CLASS,
            &lease) != TALOS_RT_OK ||
        talos_rt_v1_object_id(handle->dynamicObject) !=
            handle->dynamicIdentity) {
      setError(handle->owner, "class member receiver is invalid");
      return nullptr;
    }
    const auto *descriptor =
        talos_rt_managed_object_class_descriptor(handle->dynamicObject);
    while (descriptor && descriptor->class_id != member.classID)
      descriptor = descriptor->base;
    talos_rt_design_type_info_v1 type{};
    if (!descriptor || talos_rt_cached_design_type_info(
                           context, {info.type_offset}, &type) != TALOS_RT_OK) {
      setError(handle->owner, "class member layout is invalid", vpiInternal);
      return nullptr;
    }
    const uint64_t bytes = info.bit_width / 8 + (info.bit_width % 8 != 0);
    const bool fourState = (type.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
    // The public write entry points acquire the object lock and notify field
    // observers. Release our validation lease before entering them; the active
    // GC lane continues to protect the receiver.
    talos_rt_managed_object_release(&lease);
    {
      ContextMutexLock lock(context);
      if (!prepareVPIMutationUnlocked(handle->owner))
        return nullptr;
    }
    talos_rt_status status =
        fourState
            ? talos_rt_v1_object_write_planes(handle->dynamicObject,
                                              member.byteOffset, value.data(),
                                              unknown.data(), bytes)
            : talos_rt_v1_object_write(handle->dynamicObject, member.byteOffset,
                                       value.data(), bytes);
    if (status != TALOS_RT_OK)
      setError(handle->owner, "VPI class member write failed");
    return nullptr;
  }
  if (delayed) {
    VPIScheduledPut put;
    put.dueTime = dueTime;
    put.target.storage = storage.offset;
    put.target.selection = selection;
    put.target.bitOffset = selectionOffset;
    put.target.bitWidth = info.bit_width;
    put.storage = storage;
    put.info = info;
    TALOS_RT_TRY {
      put.object = *handle;
      put.value = value;
      put.unknown = unknown;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI scheduled event is out of memory",
               vpiSystem);
      return nullptr;
    }
    return schedulePut(handle->owner, flags, std::move(put), returnEvent);
  }
  writeDecodedValue(handle, storage, info, selection, selectionOffset,
                    value.data(), unknown.data(), flags,
                    DepositStage::Immediate);
  return nullptr;
}
