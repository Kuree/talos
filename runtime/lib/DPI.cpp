//===- DPI.cpp - Shared native and bytecode DPI-C boundary ---------------===//

#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "VPIValueChange.h"
#if defined(_MSC_VER) || defined(__MINGW32__) || defined(__CYGWIN__)
#define DPI_DLLISPEC
#elif defined(__GNUC__) || defined(__clang__)
#define DPI_EXTERN __attribute__((visibility("default")))
#endif
#include "svdpi.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>

thread_local ActiveDpiCall *activeDpiCall = nullptr;

// The suspended import frame still owns the export's dispatch and disable
// state. Only a new context import may expose a scope while SV is running.
static ActiveDpiCall *currentImport() {
  return activeDpiCall && !activeDpiCall->executingExport ? activeDpiCall
                                                          : nullptr;
}

extern "C" talos_rt_context *talos_rt_v1_dpi_current_context(void) {
  auto *call = currentImport();
  return call ? call->context : nullptr;
}

namespace {

struct ActiveCallGuard {
  explicit ActiveCallGuard(ActiveDpiCall &call) : call(call) {
    call.previous = activeDpiCall;
    activeDpiCall = &call;
  }
  ~ActiveCallGuard() { activeDpiCall = call.previous; }
  ActiveDpiCall &call;
};

bool validTimeExponent(int32_t value) { return value >= -15 && value <= 2; }

uint64_t limbCount(uint32_t width) { return (uint64_t{width} + 63) / 64; }

bool validKind(talos_rt_design_register_kind kind) {
  return kind == TALOS_RT_DBREG_BITS || kind == TALOS_RT_DBREG_LOGIC ||
         kind == TALOS_RT_DBREG_STATUS || kind == TALOS_RT_DBREG_STRING ||
         kind == TALOS_RT_DBREG_REAL32 || kind == TALOS_RT_DBREG_REAL64 ||
         kind == TALOS_RT_DBREG_OPEN_ARRAY || kind == TALOS_RT_DBREG_AGGREGATE;
}

bool validReal(talos_rt_design_register_kind kind, uint8_t flags,
               uint32_t width, const uint64_t *unknown) {
  if (kind == TALOS_RT_DBREG_REAL32)
    return flags == 0 && width == 32 && unknown == nullptr;
  if (kind == TALOS_RT_DBREG_REAL64)
    return flags == 0 && width == 64 && unknown == nullptr;
  return false;
}

bool validStringWord(const uint64_t *value) {
  char scratch[8];
  const char *bytes = nullptr;
  uint64_t size = 0;
  return value &&
         talos_rt_v1_string_view(*value, scratch, &bytes, &size) == TALOS_RT_OK;
}

bool validInput(const talos_rt_import_input_v1 &input) {
  if (!validKind(input.kind) ||
      (input.flags & ~uint8_t{TALOS_RT_DBREG_SIGNED}) != 0 ||
      input.reserved != 0 || !input.value)
    return false;
  uint32_t width = input.kind == TALOS_RT_DBREG_STATUS ? 32 : input.bit_width;
  if (width == 0 || input.bit_width != width ||
      input.limb_count != limbCount(width))
    return false;
  if (input.kind == TALOS_RT_DBREG_STRING)
    return input.flags == 0 && input.bit_width == 64 &&
           input.unknown == nullptr && validStringWord(input.value);
  if (input.kind == TALOS_RT_DBREG_OPEN_ARRAY ||
      input.kind == TALOS_RT_DBREG_AGGREGATE)
    return input.flags == 0 && input.bit_width == 64 && input.limb_count == 1 &&
           input.unknown == nullptr;
  if (input.kind == TALOS_RT_DBREG_REAL32 ||
      input.kind == TALOS_RT_DBREG_REAL64)
    return validReal(input.kind, input.flags, input.bit_width, input.unknown);
  return input.kind == TALOS_RT_DBREG_LOGIC ? input.unknown != nullptr
                                            : input.unknown == nullptr;
}

bool validOutput(const talos_rt_import_output_v1 &output) {
  if (!validKind(output.kind) ||
      (output.flags & ~uint8_t{TALOS_RT_DBREG_SIGNED}) != 0 ||
      output.reserved != 0 || !output.value)
    return false;
  uint32_t width = output.kind == TALOS_RT_DBREG_STATUS ? 32 : output.bit_width;
  if (width == 0 || output.bit_width != width ||
      output.limb_count != limbCount(width))
    return false;
  if (output.kind == TALOS_RT_DBREG_STRING)
    return output.flags == 0 && output.bit_width == 64 &&
           output.unknown == nullptr;
  if (output.kind == TALOS_RT_DBREG_OPEN_ARRAY ||
      output.kind == TALOS_RT_DBREG_AGGREGATE)
    return output.flags == 0 && output.bit_width == 64 &&
           output.limb_count == 1 && output.unknown == nullptr;
  if (output.kind == TALOS_RT_DBREG_REAL32 ||
      output.kind == TALOS_RT_DBREG_REAL64)
    return validReal(output.kind, output.flags, output.bit_width,
                     output.unknown);
  return output.kind == TALOS_RT_DBREG_LOGIC ? output.unknown != nullptr
                                             : output.unknown == nullptr;
}

void normalize(talos_rt_import_output_v1 &output) {
  if (output.kind == TALOS_RT_DBREG_STRING ||
      output.kind == TALOS_RT_DBREG_REAL32 ||
      output.kind == TALOS_RT_DBREG_REAL64 ||
      output.kind == TALOS_RT_DBREG_OPEN_ARRAY ||
      output.kind == TALOS_RT_DBREG_AGGREGATE)
    return;
  uint32_t width = output.kind == TALOS_RT_DBREG_STATUS ? 32 : output.bit_width;
  unsigned tail = width % 64;
  if (tail != 0) {
    uint64_t mask = (uint64_t{1} << tail) - 1;
    output.value[output.limb_count - 1] &= mask;
    if (output.unknown)
      output.unknown[output.limb_count - 1] &= mask;
  }
}

DpiScopeHandle *scopeFromOpaque(const svScope scope) {
  auto *call = currentImport();
  if (!call || !scope)
    return nullptr;
  for (const std::unique_ptr<DpiScopeHandle> &candidate :
       call->context->dpiScopes)
    if (candidate.get() == scope)
      return candidate.get();
  return nullptr;
}

} // namespace

DpiScopeHandle *talos_rt_find_dpi_scope(talos_rt_context *context,
                                        uint64_t id) {
  if (!context || id >= context->dpiScopes.size())
    return nullptr;
  return context->dpiScopes[static_cast<size_t>(id)].get();
}

talos_rt_status talos_rt_initialize_dpi_scopes(
    talos_rt_context *context,
    const talos_rt_execution_descriptor_v1 *execution) {
  if (!context || !execution)
    return TALOS_RT_INVALID_ARGUMENT;
  if ((execution->dpi_scopes == nullptr) != (execution->dpi_scope_count == 0) ||
      execution->dpi_reserved != 0)
    return TALOS_RT_INVALID_DESIGN;
  if (execution->dpi_scope_count == 0)
    return execution->dpi_time_precision == 0 ? TALOS_RT_OK
                                              : TALOS_RT_INVALID_DESIGN;
  if (!validTimeExponent(execution->dpi_time_precision) ||
      execution->dpi_scope_count > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_DESIGN;

  context->dpiScopes.reserve(static_cast<size_t>(execution->dpi_scope_count));
  bool sawRoot = false;
  for (uint64_t index = 0; index != execution->dpi_scope_count; ++index) {
    const talos_rt_dpi_scope_v1 &record = execution->dpi_scopes[index];
    if (record.id != index || record.reserved != 0 ||
        !validBytes(record.name, record.name_size) || record.name_size == 0 ||
        !validTimeExponent(record.time_unit) ||
        !validTimeExponent(record.time_precision) ||
        record.time_unit < record.time_precision ||
        record.time_precision < execution->dpi_time_precision)
      return TALOS_RT_INVALID_DESIGN;
    if (record.parent_id == UINT64_MAX) {
      if (sawRoot)
        return TALOS_RT_INVALID_DESIGN;
      sawRoot = true;
    } else if (record.parent_id >= record.id) {
      return TALOS_RT_INVALID_DESIGN;
    }
    auto scope = std::make_unique<DpiScopeHandle>();
    scope->context = context;
    scope->id = record.id;
    scope->parentID = record.parent_id;
    scope->name.assign(record.name, static_cast<size_t>(record.name_size));
    scope->timeUnit = record.time_unit;
    scope->timePrecision = record.time_precision;
    if (scope->name.find('\0') != std::string::npos ||
        !context->dpiScopesByName.emplace(scope->name, scope.get()).second)
      return TALOS_RT_INVALID_DESIGN;
    context->dpiScopes.push_back(std::move(scope));
  }
  return sawRoot ? TALOS_RT_OK : TALOS_RT_INVALID_DESIGN;
}

static talos_rt_status
importCallImpl(talos_rt_context *context, const talos_rt_import_site_v1 *site,
               const talos_rt_import_input_v1 *inputs, uint32_t inputCount,
               talos_rt_import_output_v1 *outputs, uint32_t outputCount,
               bool exposeContext) {
  if (!context || !site || (inputs == nullptr && inputCount != 0) ||
      (outputs == nullptr && outputCount != 0))
    return TALOS_RT_INVALID_ARGUMENT;
  constexpr uint32_t validFlags =
      TALOS_RT_IMPORT_PURE | TALOS_RT_IMPORT_CONTEXT | TALOS_RT_IMPORT_TASK;
  if (site->version != TALOS_RT_VERSION || site->import_id == 0 ||
      site->reserved != 0 || (site->flags & ~validFlags) != 0 ||
      ((site->flags & TALOS_RT_IMPORT_PURE) != 0 &&
       (site->flags & (TALOS_RT_IMPORT_CONTEXT | TALOS_RT_IMPORT_TASK)) != 0) ||
      exposeContext != ((site->flags & TALOS_RT_IMPORT_CONTEXT) != 0) ||
      !validBytes(site->source_file, site->source_file_size))
    return TALOS_RT_INVALID_ARGUMENT;
  for (uint32_t index = 0; index != inputCount; ++index)
    if (!validInput(inputs[index]))
      return TALOS_RT_INVALID_ARGUMENT;
  for (uint32_t index = 0; index != outputCount; ++index)
    if (!validOutput(outputs[index]))
      return TALOS_RT_INVALID_ARGUMENT;

  DpiScopeHandle *scope = nullptr;
  ImportBinding binding;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (exposeContext && site->scope_id != UINT64_MAX) {
      scope = talos_rt_find_dpi_scope(context, site->scope_id);
      if (!scope)
        return TALOS_RT_INVALID_ARGUMENT;
    }
    auto found = context->imports.find(site->import_id);
    if (found == context->imports.end())
      return TALOS_RT_TIER_UNAVAILABLE;
    binding = found->second;
  }
  if (binding.abiSignature != 0 && site->abi_signature != 0 &&
      binding.abiSignature != site->abi_signature)
    return TALOS_RT_ARGUMENT_MISMATCH;

  for (uint32_t index = 0; index != outputCount; ++index) {
    if (outputs[index].kind == TALOS_RT_DBREG_OPEN_ARRAY ||
        outputs[index].kind == TALOS_RT_DBREG_AGGREGATE)
      continue;
    if (outputs[index].kind == TALOS_RT_DBREG_REAL32 ||
        outputs[index].kind == TALOS_RT_DBREG_REAL64)
      std::memset(outputs[index].value, 0, outputs[index].bit_width / 8);
    else
      std::fill_n(outputs[index].value, outputs[index].limb_count, uint64_t{0});
    if (outputs[index].unknown)
      std::fill_n(outputs[index].unknown, outputs[index].limb_count,
                  uint64_t{0});
  }

  auto finishOutputs = [&](talos_rt_status status) {
    if (status != TALOS_RT_OK)
      return status;
    for (uint32_t index = 0; index != outputCount; ++index) {
      if (outputs[index].kind == TALOS_RT_DBREG_STRING &&
          !validStringWord(outputs[index].value))
        return TALOS_RT_INVALID_HANDLE;
      normalize(outputs[index]);
    }
    return TALOS_RT_OK;
  };

  // A non-context import cannot call an exported SystemVerilog subroutine or
  // use the svScope / caller-info API. Keep that common native boundary free
  // of ActiveDpiCall construction, source-string allocation, and TLS writes.
  if (!exposeContext)
    return guarded(context, [&] {
      talos_rt_status status =
          binding.callback(context, site->import_id, inputs, inputCount,
                           outputs, outputCount, binding.userData);
      if (status == TALOS_RT_DPI_DISABLE_UNSUPPORTED)
        return TALOS_RT_FATAL;
      return finishOutputs(status);
    });

  ContextTransaction transaction(context);
  return guarded(context, [&] {
    ActiveDpiCall call;
    call.context = context;
    call.scope = scope;
    call.importFlags = site->flags;
    if (site->source_file_size != 0)
      call.callerFile.assign(site->source_file,
                             static_cast<size_t>(site->source_file_size));
    call.callerLine = site->source_line;
    ActiveCallGuard active(call);
    talos_rt_status status =
        binding.callback(context, site->import_id, inputs, inputCount, outputs,
                         outputCount, binding.userData);
    if (call.exportStatus != TALOS_RT_OK)
      return call.exportStatus;
    bool task = (site->flags & TALOS_RT_IMPORT_TASK) != 0;
    bool returnedDisabled = status == TALOS_RT_DPI_DISABLE_UNSUPPORTED;
    if (call.disabledState) {
      if (task) {
        if (!returnedDisabled)
          return TALOS_RT_FATAL;
      } else {
        if (status != TALOS_RT_OK || !call.disableAcknowledged)
          return TALOS_RT_FATAL;
        return TALOS_RT_DPI_DISABLE_UNSUPPORTED;
      }
    } else if (returnedDisabled) {
      return TALOS_RT_FATAL;
    }
    if (status != TALOS_RT_OK)
      return status;
    return finishOutputs(TALOS_RT_OK);
  });
}

extern "C" talos_rt_status talos_rt_v1_import_call(
    talos_rt_context *context, const talos_rt_import_site_v1 *site,
    const talos_rt_import_input_v1 *inputs, uint32_t inputCount,
    talos_rt_import_output_v1 *outputs, uint32_t outputCount) {
  if (!site)
    return TALOS_RT_INVALID_ARGUMENT;
  const bool exposeContext = (site->flags & TALOS_RT_IMPORT_CONTEXT) != 0;
  // Only a context import may call VPI (IEEE 1800-2023 35.5.1.3,
  // lrm-2023.txt:64136-64137); it and the callbacks its calls cause run above
  // its caller's activation.
  std::optional<UnheldApplicationCall> caller;
  if (exposeContext)
    caller.emplace(context);
  talos_rt_status status = importCallImpl(context, site, inputs, inputCount,
                                          outputs, outputCount, exposeContext);
  // A kill of the calling process while its import ran an exported subroutine
  // ends the process without returning (IEEE 1800-2023 9.7, 35.5.1.5).
  if (status == TALOS_RT_PROCESS_KILLED_CURRENT && context &&
      context->activeNativeProcess)
    releasePassedReferences(context, context->activeNativeProcess);
  return context && context->vpiState
             ? talos_rt_vpi_after_client_return(context, status)
             : status;
}

extern "C" talos_rt_status talos_rt_v1_import_call_noncontext(
    talos_rt_context *context, const talos_rt_import_site_v1 *site,
    const talos_rt_import_input_v1 *inputs, uint32_t inputCount,
    talos_rt_import_output_v1 *outputs, uint32_t outputCount) {
  talos_rt_status status = importCallImpl(context, site, inputs, inputCount,
                                          outputs, outputCount, false);
  return context && context->vpiState
             ? talos_rt_vpi_after_client_return(context, status)
             : status;
}

extern "C" talos_rt_status talos_rt_v1_import_call_words(
    talos_rt_context *context, uint32_t importID, uint64_t signature,
    talos_rt_word_import_adapter adapter, uint64_t *words) {
  if (!context || !importID || !adapter || !words)
    return TALOS_RT_INVALID_ARGUMENT;
  auto status = guarded(context, [&] {
    ImportBinding binding;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      auto found = context->imports.find(importID);
      if (found == context->imports.end())
        return talos_rt_status{TALOS_RT_TIER_UNAVAILABLE};
      binding = found->second;
    }
    if (binding.abiSignature && signature && binding.abiSignature != signature)
      return talos_rt_status{TALOS_RT_ARGUMENT_MISMATCH};
    auto result = adapter(context, binding.callback, binding.userData, words);
    return result == TALOS_RT_DPI_DISABLE_UNSUPPORTED
               ? talos_rt_status{TALOS_RT_FATAL}
               : result;
  });
  return context->vpiState ? talos_rt_vpi_after_client_return(context, status)
                           : status;
}

extern "C" talos_rt_status talos_rt_v1_import_call_guarded(
    talos_rt_status priorStatus, talos_rt_context *context,
    const talos_rt_import_site_v1 *site, const talos_rt_import_input_v1 *inputs,
    uint32_t inputCount, talos_rt_import_output_v1 *outputs,
    uint32_t outputCount) {
  if (priorStatus != TALOS_RT_OK)
    return priorStatus;
  return talos_rt_v1_import_call(context, site, inputs, inputCount, outputs,
                                 outputCount);
}

extern "C" talos_rt_status talos_rt_v1_import_call_noncontext_guarded(
    talos_rt_status priorStatus, talos_rt_context *context,
    const talos_rt_import_site_v1 *site, const talos_rt_import_input_v1 *inputs,
    uint32_t inputCount, talos_rt_import_output_v1 *outputs,
    uint32_t outputCount) {
  if (priorStatus != TALOS_RT_OK)
    return priorStatus;
  return talos_rt_v1_import_call_noncontext(context, site, inputs, inputCount,
                                            outputs, outputCount);
}

extern "C" talos_rt_status
talos_rt_v1_dpi_string_copy(talos_rt_context *context, const char *string,
                            talos_rt_string_v1 *outString) {
  if (!context || !outString)
    return TALOS_RT_INVALID_ARGUMENT;
  // Extension: a null C string reads as "". IEEE 1800-2023 H.8.10 has the C
  // side write "a valid and initialized const char* address" for an output
  // string (and H.8.10.1 for aggregate members), but UVM's DPI code and other
  // simulators return NULL for an empty string.
  if (!string) {
    *outString = 0;
    return TALOS_RT_OK;
  }
  talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
  if (!lane)
    return TALOS_RT_INVALID_LIFECYCLE;
  return talos_rt_v1_string_create(lane, string, std::strlen(string),
                                   outString);
}

extern "C" const char *svDpiVersion(void) { return "1800-2005"; }

extern "C" svBit svGetBitselBit(const svBitVecVal *source, int index) {
  if (!source || index < 0)
    return sv_0;
  return static_cast<svBit>((source[static_cast<unsigned>(index) / 32] >>
                             (static_cast<unsigned>(index) % 32)) &
                            1U);
}

extern "C" svLogic svGetBitselLogic(const svLogicVecVal *source, int index) {
  if (!source || index < 0)
    return sv_0;
  unsigned word = static_cast<unsigned>(index) / 32;
  unsigned bit = static_cast<unsigned>(index) % 32;
  return static_cast<svLogic>(((source[word].aval >> bit) & 1U) |
                              (((source[word].bval >> bit) & 1U) << 1));
}

extern "C" void svPutBitselBit(svBitVecVal *destination, int index,
                               svBit source) {
  if (!destination || index < 0)
    return;
  unsigned word = static_cast<unsigned>(index) / 32;
  unsigned bit = static_cast<unsigned>(index) % 32;
  uint32_t mask = uint32_t{1} << bit;
  destination[word] =
      (destination[word] & ~mask) | (static_cast<uint32_t>(source & 1U) << bit);
}

extern "C" void svPutBitselLogic(svLogicVecVal *destination, int index,
                                 svLogic source) {
  if (!destination || index < 0)
    return;
  unsigned word = static_cast<unsigned>(index) / 32;
  unsigned bit = static_cast<unsigned>(index) % 32;
  uint32_t mask = uint32_t{1} << bit;
  destination[word].aval = (destination[word].aval & ~mask) |
                           (static_cast<uint32_t>(source & 1U) << bit);
  destination[word].bval = (destination[word].bval & ~mask) |
                           (static_cast<uint32_t>((source >> 1) & 1U) << bit);
}

extern "C" void svGetPartselBit(svBitVecVal *destination,
                                const svBitVecVal *source, int index,
                                int width) {
  if (!destination)
    return;
  if (!source || index < 0 || width <= 0 || width > 32)
    return;
  uint32_t selected = 0;
  for (int bit = 0; bit != width; ++bit)
    selected |= static_cast<uint32_t>(svGetBitselBit(source, index + bit))
                << bit;
  uint32_t mask = width == 32 ? UINT32_MAX : (uint32_t{1} << width) - 1;
  *destination = (*destination & ~mask) | selected;
}

extern "C" void svGetPartselLogic(svLogicVecVal *destination,
                                  const svLogicVecVal *source, int index,
                                  int width) {
  if (!destination)
    return;
  if (!source || index < 0 || width <= 0 || width > 32)
    return;
  uint32_t aval = 0;
  uint32_t bval = 0;
  for (int bit = 0; bit != width; ++bit) {
    svLogic value = svGetBitselLogic(source, index + bit);
    aval |= static_cast<uint32_t>(value & 1U) << bit;
    bval |= static_cast<uint32_t>((value >> 1) & 1U) << bit;
  }
  uint32_t mask = width == 32 ? UINT32_MAX : (uint32_t{1} << width) - 1;
  destination->aval = (destination->aval & ~mask) | aval;
  destination->bval = (destination->bval & ~mask) | bval;
}

extern "C" void svPutPartselBit(svBitVecVal *destination,
                                const svBitVecVal source, int index,
                                int width) {
  if (!destination || index < 0 || width <= 0 || width > 32)
    return;
  for (int bit = 0; bit != width; ++bit)
    svPutBitselBit(destination, index + bit,
                   static_cast<svBit>((source >> bit) & 1U));
}

extern "C" void svPutPartselLogic(svLogicVecVal *destination,
                                  const svLogicVecVal source, int index,
                                  int width) {
  if (!destination || index < 0 || width <= 0 || width > 32)
    return;
  for (int bit = 0; bit != width; ++bit) {
    svLogic value = static_cast<svLogic>(((source.aval >> bit) & 1U) |
                                         (((source.bval >> bit) & 1U) << 1));
    svPutBitselLogic(destination, index + bit, value);
  }
}

// IEEE 1800-2023 H.14.2: the opaque packed-array handle of an SV3.1a ("DPI")
// declaration points at the canonical words, so conversion is a copy.
static int packedWordCount(int width) {
  return width > 0 ? 1 + (width - 1) / 32 : 0;
}

extern "C" int svSizeOfBitPackedArr(int width) {
  return static_cast<int>(sizeof(svBitVecVal)) * packedWordCount(width);
}

extern "C" int svSizeOfLogicPackedArr(int width) {
  return static_cast<int>(sizeof(svLogicVecVal)) * packedWordCount(width);
}

extern "C" void svPutBitVec32(svBitPackedArrRef destination,
                              const svBitVec32 *source, int width) {
  if (!destination || !source || width <= 0)
    return;
  std::memcpy(destination, source, svSizeOfBitPackedArr(width));
}

extern "C" void svPutLogicVec32(svLogicPackedArrRef destination,
                                const svLogicVec32 *source, int width) {
  if (!destination || !source)
    return;
  auto *words = static_cast<svLogicVecVal *>(destination);
  for (int word = 0, count = packedWordCount(width); word < count; ++word) {
    words[word].aval = source[word].c;
    words[word].bval = source[word].d;
  }
}

extern "C" void svGetBitVec32(svBitVec32 *destination,
                              const svBitPackedArrRef source, int width) {
  if (!destination || !source || width <= 0)
    return;
  std::memcpy(destination, source, svSizeOfBitPackedArr(width));
}

extern "C" void svGetLogicVec32(svLogicVec32 *destination,
                                const svLogicPackedArrRef source, int width) {
  if (!destination || !source)
    return;
  const auto *words = static_cast<const svLogicVecVal *>(source);
  for (int word = 0, count = packedWordCount(width); word < count; ++word) {
    destination[word].c = words[word].aval;
    destination[word].d = words[word].bval;
  }
}

extern "C" svBit svGetSelectBit(const svBitPackedArrRef source, int index) {
  return svGetBitselBit(static_cast<const svBitVecVal *>(source), index);
}

extern "C" svLogic svGetSelectLogic(const svLogicPackedArrRef source,
                                    int index) {
  return svGetBitselLogic(static_cast<const svLogicVecVal *>(source), index);
}

extern "C" void svPutSelectBit(svBitPackedArrRef destination, int index,
                               svBit value) {
  svPutBitselBit(static_cast<svBitVecVal *>(destination), index, value);
}

extern "C" void svPutSelectLogic(svLogicPackedArrRef destination, int index,
                                 svLogic value) {
  svPutBitselLogic(static_cast<svLogicVecVal *>(destination), index, value);
}

extern "C" void svGetPartSelectBit(svBitVec32 *destination,
                                   const svBitPackedArrRef source, int index,
                                   int width) {
  svGetPartselBit(destination, static_cast<const svBitVecVal *>(source), index,
                  width);
}

extern "C" svBitVec32 svGetBits(const svBitPackedArrRef source, int index,
                                int width) {
  svBitVec32 value = 0;
  svGetPartSelectBit(&value, source, index, width);
  return value;
}

extern "C" svBitVec32 svGet32Bits(const svBitPackedArrRef source, int index) {
  return svGetBits(source, index, 32);
}

extern "C" uint64_t svGet64Bits(const svBitPackedArrRef source, int index) {
  return static_cast<uint64_t>(svGetBits(source, index, 32)) |
         (static_cast<uint64_t>(svGetBits(source, index + 32, 32)) << 32);
}

extern "C" void svGetPartSelectLogic(svLogicVec32 *destination,
                                     const svLogicPackedArrRef source,
                                     int index, int width) {
  if (!destination)
    return;
  svLogicVecVal part{destination->c, destination->d};
  svGetPartselLogic(&part, static_cast<const svLogicVecVal *>(source), index,
                    width);
  destination->c = part.aval;
  destination->d = part.bval;
}

extern "C" void svPutPartSelectBit(svBitPackedArrRef destination,
                                   const svBitVec32 source, int index,
                                   int width) {
  svPutPartselBit(static_cast<svBitVecVal *>(destination), source, index,
                  width);
}

extern "C" void svPutPartSelectLogic(svLogicPackedArrRef destination,
                                     const svLogicVec32 source, int index,
                                     int width) {
  svPutPartselLogic(static_cast<svLogicVecVal *>(destination),
                    svLogicVecVal{source.c, source.d}, index, width);
}

extern "C" svScope svGetScope(void) {
  auto *call = currentImport();
  return call ? call->scope : nullptr;
}

extern "C" svScope svSetScope(const svScope scope) {
  DpiScopeHandle *next = scopeFromOpaque(scope);
  if (!next)
    return nullptr;
  DpiScopeHandle *previous = activeDpiCall->scope;
  activeDpiCall->scope = next;
  return previous;
}

extern "C" const char *svGetNameFromScope(const svScope scope) {
  DpiScopeHandle *handle = scopeFromOpaque(scope);
  return handle ? handle->name.c_str() : nullptr;
}

extern "C" svScope svGetScopeFromName(const char *scopeName) {
  auto *call = currentImport();
  if (!call || !scopeName)
    return nullptr;
  auto found = call->context->dpiScopesByName.find(scopeName);
  return found == call->context->dpiScopesByName.end() ? nullptr
                                                       : found->second;
}

extern "C" int svPutUserData(const svScope scope, void *userKey,
                             void *userData) {
  DpiScopeHandle *handle = scopeFromOpaque(scope);
  if (!handle || !userData)
    return -1;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(handle->context->mutex);
    handle->userData.insert_or_assign(userKey, userData);
    return 0;
  }
  TALOS_RT_CATCH_ALL { return -1; }
}

extern "C" void *svGetUserData(const svScope scope, void *userKey) {
  DpiScopeHandle *handle = scopeFromOpaque(scope);
  if (!handle)
    return nullptr;
  std::lock_guard<TalosContextMutex> lock(handle->context->mutex);
  auto found = handle->userData.find(userKey);
  return found == handle->userData.end() ? nullptr : found->second;
}

extern "C" int svGetCallerInfo(const char **fileName, int *lineNumber) {
  auto *call = currentImport();
  if (!call || call->callerFile.empty() || call->callerLine == 0 || !fileName ||
      !lineNumber)
    return 0;
  *fileName = call->callerFile.c_str();
  *lineNumber = static_cast<int>(call->callerLine);
  return 1;
}

extern "C" int svIsDisabledState(void) {
  auto *call = currentImport();
  return call && call->disabledState;
}
extern "C" void svAckDisabledState(void) {
  if (auto *call = currentImport(); call && call->disabledState)
    call->disableAcknowledged = true;
}

namespace {

// IEEE 1800-2023 H.13: the time unit and precision of a scope, or with a NULL
// scope those of simulation time, which is the design's global precision.
// They are the values vpi_get() reports for vpiTimeUnit and vpiTimePrecision.
bool getScopeTimescale(const svScope scope, int32_t &unit, int32_t &precision) {
  if (!currentImport() || !activeDpiCall->context->execution)
    return false;
  if (!scope) {
    unit = precision = activeDpiCall->context->execution->dpi_time_precision;
    return true;
  }
  DpiScopeHandle *handle = scopeFromOpaque(scope);
  if (!handle)
    return false;
  unit = handle->timeUnit;
  precision = handle->timePrecision;
  return true;
}

} // namespace

extern "C" int svGetTime(const svScope scope, svTimeVal *time) {
  int32_t unit = 0;
  int32_t precision = 0;
  if (!time || !getScopeTimescale(scope, unit, precision))
    return -1;
  // As vpi_get_time(): simulation time counts ticks of the global precision,
  // and scaled real time expresses them in the scope's time unit.
  int32_t global = activeDpiCall->context->execution->dpi_time_precision;
  uint64_t ticks = activeDpiCall->context->schedulerTime;
  switch (time->type) {
  case sv_sim_time:
    time->high = static_cast<uint32_t>(ticks >> 32);
    time->low = static_cast<uint32_t>(ticks);
    time->real = 0.0;
    return 0;
  case sv_scaled_real_time:
    time->high = 0;
    time->low = 0;
    time->real = static_cast<double>(
        static_cast<long double>(ticks) *
        std::pow(10.0L, static_cast<long double>(global - unit)));
    return 0;
  default:
    return -1;
  }
}

extern "C" int svGetTimeUnit(const svScope scope, int32_t *timeUnit) {
  int32_t precision = 0;
  return timeUnit && getScopeTimescale(scope, *timeUnit, precision) ? 0 : -1;
}

extern "C" int svGetTimePrecision(const svScope scope, int32_t *timePrecision) {
  int32_t unit = 0;
  return timePrecision && getScopeTimescale(scope, unit, *timePrecision) ? 0
                                                                         : -1;
}
