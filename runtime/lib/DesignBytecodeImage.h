//===- DesignBytecodeImage.h - Validated bytecode image model ---*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_DESIGNBYTECODEIMAGE_H
#define TALOS_RUNTIME_LIB_DESIGNBYTECODEIMAGE_H

#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace talos::designbytecode {

constexpr uint32_t kInvalidRegister = UINT32_MAX;
constexpr uint32_t kReleaseEpochStateDescriptor = UINT32_MAX - 2;
/// What a kReleaseEpochStateDescriptor record says, in its `argument`.
enum ReleaseEpochKind : uint32_t {
  /// A release of the part advances the epoch.
  kReleaseEpochCounter = 0,
  /// That evaluates the part again without a delay.
  kReleaseEpochPart = 1,
  /// Both, for a procedural assign. A kReleaseEpochOwner record follows.
  kReleaseEpochAssign = 2,
  /// The assign is active while the 64 bits at valueOffset hold the value in
  /// unknownOffset.
  kReleaseEpochOwner = 3,
};
constexpr uint32_t kNetStateDescriptor = UINT32_MAX - 1;
constexpr uint32_t kDriverStateDescriptor = UINT32_MAX;
constexpr uint32_t kAutomaticHandleKind = UINT32_C(1) << 30;
constexpr uint32_t kLocalHandleKind = UINT32_C(1) << 31;
constexpr int64_t kInvalidHandleStart = INT64_MIN;

inline bool decodeAutomaticHandle(uint64_t handle, uint32_t &id,
                                  int64_t &offset) {
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(handle, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_AUTOMATIC)
    return false;
  id = decoded.id;
  offset = decoded.offset;
  return true;
}

inline bool decodeStaticHandle(uint64_t handle, uint32_t &id, int64_t &offset) {
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(handle, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
    return false;
  id = decoded.id;
  offset = decoded.offset;
  return true;
}

inline bool decodeGlobalHandle(uint64_t handle, int64_t &offset) {
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(handle, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_GLOBAL)
    return false;
  offset = decoded.offset;
  return true;
}

inline uint64_t encodeGlobalHandle(int64_t offset) {
  return talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_GLOBAL, 0,
                                       offset);
}
inline uint64_t encodeAutomaticHandle(uint32_t id, int64_t offset) {
  return talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_AUTOMATIC, id,
                                       offset);
}
inline uint64_t encodeStaticHandle(uint32_t id, int64_t offset) {
  return talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC, id,
                                       offset);
}

inline bool isDynamicEventStableHandle(uint64_t stable) {
  // Payload zero is the compiler-reserved Preponed snapshot event. It is an
  // event identity for canonical bytecode captures even though it remains
  // deliberately invalid for ordinary state-handle decoding.
  return talos_rt_stable_handle_is_dynamic_event(stable);
}

inline bool isDynamicEventHandle(uint32_t kind, uint64_t stable) {
  uint32_t descriptorKind = kind & ~(kLocalHandleKind | kAutomaticHandleKind);
  return descriptorKind == TALOS_RT_DESCRIPTOR_EVENT &&
         isDynamicEventStableHandle(stable);
}

inline bool encodeCanonicalHandle(const uint8_t *address, uint64_t &stable,
                                  uint32_t referenceWidth = 0) {
  uint32_t kind = 0;
  int64_t start = kInvalidHandleStart;
  std::memcpy(&kind, address, sizeof(kind));
  std::memcpy(&start, address + 16, sizeof(start));
  if ((kind & kLocalHandleKind) != 0)
    return false;
  uint32_t descriptorKind = kind & ~(kLocalHandleKind | kAutomaticHandleKind);
  if (referenceWidth && descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE)
    return false;
  // Event null uses an all-ones descriptor coordinate rather than the
  // out-of-range state-view sentinel. Preserve it as the canonical all-ones
  // stable handle when an event crosses a frame or state-storage boundary.
  if (descriptorKind == TALOS_RT_DESCRIPTOR_EVENT && start == -1) {
    stable = UINT64_MAX;
    return true;
  }
  if (start == kInvalidHandleStart) {
    if (referenceWidth)
      return false;
    stable = UINT64_MAX;
    return true;
  }
  uint64_t raw = static_cast<uint64_t>(start);
  if (isDynamicEventHandle(kind, raw)) {
    stable = raw;
    return true;
  }
  stable = encodeGlobalHandle(start);
  uint64_t base = 0;
  std::memcpy(&base, address + 8, sizeof(base));
  uint32_t id = 0;
  int64_t begin = 0;
  if ((kind & kAutomaticHandleKind) != 0) {
    if (!decodeAutomaticHandle(base, id, begin))
      return false;
    stable = encodeAutomaticHandle(id, start);
  } else if (decodeStaticHandle(base, id, begin)) {
    stable = encodeStaticHandle(id, start);
  } else {
    begin = static_cast<int64_t>(base);
  }
  if (referenceWidth) {
    int64_t end = 0;
    std::memcpy(&end, address + 24, sizeof(end));
    // A native word cannot carry a view's clipped bounds. IEEE 1800-2023
    // 13.5.2 requires the same alias, so retain bytecode if native access
    // could reach bits outside the interpreter's original reference view.
    if (start < begin || end < start ||
        uint64_t{referenceWidth} > uint64_t(end) - uint64_t(start))
      return false;
  }
  return stable != UINT64_MAX;
}

// Scheduler events carry an identity, not a state view. Materialize the
// bytecode record from the same one-word identity stored in canonical frames,
// coverage captures and argument-reference cells.
inline bool decodeCanonicalEventHandle(uint64_t stable, uint8_t *address) {
  int64_t start = -1;
  if (stable != UINT64_MAX) {
    if (isDynamicEventStableHandle(stable))
      start = static_cast<int64_t>(stable);
    else if (!decodeGlobalHandle(stable, start))
      return false;
  }
  uint64_t words[4] = {TALOS_RT_DESCRIPTOR_EVENT, static_cast<uint64_t>(start),
                       static_cast<uint64_t>(start),
                       static_cast<uint64_t>(start == -1 || start == INT64_MAX
                                                 ? start
                                                 : start + 1)};
  std::memcpy(address, words, sizeof(words));
  return true;
}

struct Image {
  const uint8_t *data = nullptr;
  uint64_t size = 0;
  uint64_t functions = 0, functionCount = 0;
  uint64_t layouts = 0, layoutCount = 0;
  uint64_t code = 0, instructionCount = 0;
  uint64_t operands = 0, operandCount = 0;
  uint64_t constants = 0, constantSize = 0;
  uint64_t continuations = 0, continuationCount = 0;
  uint64_t intrinsics = 0, intrinsicCount = 0;
  uint64_t sites = 0, siteCount = 0;
  uint64_t stateDescriptors = 0, stateDescriptorCount = 0;
  uint64_t connectivity = 0, connectivityCount = 0;
  uint64_t shapes = 0, shapeCount = 0;
  uint64_t stateBitCount = 0;
  // Compact code (TALOS_RT_DESIGN_BYTECODE_COMPACT_CODE): `code` holds
  // instructionCount u32 offsets, then codeSize - 4 * instructionCount bytes
  // of encoded instructions.
  bool compactCode = false;
  /// Whether the design was compiled with two states.
  bool twoState = false;
  uint64_t codeSize = 0;
};

struct Function {
  uint64_t id = 0, initialScheduleRank = UINT32_MAX;
  uint64_t firstInstruction = 0, instructionCount = 0;
  uint64_t firstLayout = 0, layoutCount = 0;
  uint32_t argumentCount = 0, resultCount = 0;
  uint64_t scratchSize = 0, scratchAlignment = 0;
  uint64_t firstContinuation = 0, continuationCount = 0;
  uint64_t flags = 0;
};

struct Layout {
  uint8_t kind = 0, flags = 0;
  uint32_t width = 0;
  uint64_t offset = 0, size = 0, auxiliary = 0;
};

// The observer returns a value plane and, for logic, an X/Z plane.
// The bytecode register layout already specifies its representation.
inline bool
matchesObserverResult(const Layout &result,
                      const talos_rt_observer_descriptor_v1 &observer) {
  if (result.width != observer.result_width)
    return false;
  if (observer.flags & TALOS_RT_OBSERVER_FOUR_STATE)
    return result.kind == TALOS_RT_DBREG_LOGIC;
  return result.kind == TALOS_RT_DBREG_BITS ||
         result.kind == TALOS_RT_DBREG_REAL32 ||
         result.kind == TALOS_RT_DBREG_REAL64;
}

struct Instruction {
  uint16_t opcode = 0, flags = 0;
  uint32_t destination = 0, source0 = 0, source1 = 0, source2 = 0;
  uint32_t auxiliary = 0;
  uint64_t immediate = 0;
};

/// The opcode selects a single operand record. Offsets are bytes from the
/// start of scratch, except frame offsets (from the canonical frame) and
/// branch targets (instruction indices relative to the function).
enum class FastKind : uint16_t;
struct FastOp {
  FastKind kind{};
  uint8_t width = 0;
  union {
    uint8_t sourceWidth = 0;
    uint8_t shift;
  };
  union {
    uint32_t destination = 0;
    uint32_t storeValue;
  };
  union {
    struct {
      uint32_t lhs, rhs;
      uint64_t mask;
    } words;
    struct {
      uint32_t input;
      uint64_t value;
    } immediate;
    struct {
      uint32_t count;
    } skip;
    struct {
      uint32_t offset, size, count;
    } run;
    struct {
      uint32_t handle, bits, cache;
    } wide;
    struct {
      uint64_t value, unknown;
    } literal;
    struct {
      const uint8_t *data;
      uint32_t size;
    } bytes;
    struct {
      uint32_t input, low;
      uint64_t mask;
    } extract;
    struct {
      uint32_t input, index, inputWidth, planeBytes;
    } window;
    struct {
      uint32_t lhs, rhs, condition;
    } select;
    struct {
      uint32_t base, part, index;
      uint8_t low, indexWidth;
    } insert;
    struct {
      uint32_t condition, target, count, first;
    } jump;
    struct {
      uint32_t offset, size, displacement, registerSize;
    } frame;
    struct {
      uint32_t offset, descriptor, bits, cache;
    } handle;
    struct {
      uint32_t base, bits, low, index;
    } slice;
    struct {
      uint32_t handle, value, cache;
      uint16_t flags;
      bool changeFour;
    } state;
    struct {
      uint32_t limb;
      uint64_t mask;
    } boundLoad;
    struct {
      uint32_t bit, cache;
      uint64_t mask;
    } boundStore;
    struct {
      uint32_t input;
      bool descending, packed;
      uint64_t highMask;
    } index;
  };
};
static_assert(sizeof(FastOp) <= 24);

/// Static registrations for handle construction, restores and state access.
/// Registrations are immutable for the lifetime of the context.
struct StaticView {
  uint32_t id = 0;
  uint32_t registrations =
      0; // MAKE_HANDLE only, bounded by the static id space.
  uint64_t offset = 0, width = 0;
};

struct FastPlan {
  std::vector<FastOp> code;
  std::vector<StaticView> views;
  // Byte ranges whose first read may precede a definition. External
  // scratch and managed frames always retain full initialization.
  std::vector<std::pair<uint32_t, uint32_t>> clear;
  bool privateScratch = false;
  bool folded = false;
};

struct Continuation {
  uint32_t function = 0, id = 0;
  uint64_t instruction = 0;
  uint32_t scheduleRank = UINT32_MAX, reserved = 0;
};

struct IntrinsicSignature {
  uint32_t id = 0, inputCount = 0, outputCount = 0, flags = 0;
};
struct IntrinsicSite {
  uint32_t intrinsic = 0, firstOperand = 0, inputCount = 0, outputCount = 0;
};
struct CaptureRecord {
  uint32_t function = 0, argument = 0;
  uint64_t valueOffset = 0, unknownOffset = 0, planeSize = 0;
};
struct ConnectivityRecord {
  uint64_t lhsOffset = 0, rhsOffset = 0, width = 0;
  uint8_t lhsResolution = 0, rhsResolution = 0, flags = 0, reserved = 0;
  uint32_t tailReserved = 0;
};

inline uint8_t decodeNetResolution(uint32_t argument) {
  return static_cast<uint8_t>(((argument >> 1) & 3) | ((argument >> 3) & 12));
}

inline uint8_t decodeDriverResolution(uint32_t argument) {
  return static_cast<uint8_t>(((argument >> 1) & 3) | ((argument >> 10) & 12));
}

uint32_t functionHomeRegion(const Function &function);

// Little-endian image fields. The interpreter decodes an instruction and its
// operand layouts on every step, so these stay inline.
inline uint16_t read16(const uint8_t *data) {
  return uint16_t{data[0]} |
         static_cast<uint16_t>(static_cast<uint16_t>(data[1]) << 8);
}
inline uint32_t read32(const uint8_t *data) {
  uint32_t value = 0;
  for (unsigned byte = 0; byte != 4; ++byte)
    value |= uint32_t{data[byte]} << (byte * 8);
  return value;
}
inline uint64_t read64(const uint8_t *data) {
  uint64_t value = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    value |= uint64_t{data[byte]} << (byte * 8);
  return value;
}

/// A register's layout record: {u32 shape index, u32 frame offset}.
constexpr uint64_t kLayoutSize = 8;
/// A register shape: {u8 kind, u8 flags, u16 reserved, u32 width, u64 size,
/// u64 auxiliary}. Registers share shapes (two-tier B4: BP's 637,587 registers
/// have 507 shapes), so only the frame offset is per register.
constexpr uint64_t kShapeSize = 24;
constexpr uint64_t kInstructionSize = TALOS_RT_DESIGN_BYTECODE_INSTRUCTION_SIZE;

/// The layout of `function`'s register `index`. Image validation proves every
/// layout record names an existing shape.
inline Layout layoutAt(const Image &image, const Function &function,
                       uint32_t index) {
  const uint8_t *record =
      image.data + image.layouts + (function.firstLayout + index) * kLayoutSize;
  const uint8_t *shape =
      image.data + image.shapes + uint64_t{read32(record)} * kShapeSize;
  return {shape[0],           shape[1],          read32(shape + 4),
          read32(record + 4), read64(shape + 8), read64(shape + 16)};
}

/// Decodes compact instruction `index`. A malformed encoding (bytes out of
/// its range, overlong or out-of-range fields, reserved mask bits, bytes left
/// over) decodes to opcode UINT16_MAX, which code validation rejects before
/// anything runs it.
Instruction compactInstructionAt(const Image &image, uint64_t index);

inline Instruction instructionAt(const Image &image, uint64_t index) {
  if (image.compactCode)
    return compactInstructionAt(image, index);
  const uint8_t *data = image.data + image.code + index * kInstructionSize;
  return {read16(data),      read16(data + 2),  read32(data + 4),
          read32(data + 8),  read32(data + 12), read32(data + 16),
          read32(data + 20), read64(data + 24)};
}

inline bool isNativeTaskCall(const Instruction &instruction) {
  return instruction.opcode == TALOS_RT_DB_NATIVE_DIRECT_TASK_CALL ||
         instruction.opcode == TALOS_RT_DB_NATIVE_VIRTUAL_TASK_CALL ||
         instruction.opcode == TALOS_RT_DB_NATIVE_INTERFACE_TASK_CALL;
}

inline bool isNativeMethodCall(const Instruction &instruction) {
  return instruction.opcode == TALOS_RT_DB_NATIVE_VIRTUAL_CALL ||
         instruction.opcode == TALOS_RT_DB_NATIVE_INTERFACE_CALL ||
         instruction.opcode == TALOS_RT_DB_NATIVE_DIRECT_CALL ||
         isNativeTaskCall(instruction);
}

inline bool isStaticMethodCall(const Instruction &instruction) {
  return (instruction.opcode == TALOS_RT_DB_NATIVE_DIRECT_CALL ||
          instruction.opcode == TALOS_RT_DB_NATIVE_DIRECT_TASK_CALL) &&
         instruction.source0 == UINT32_MAX;
}

struct NativeMethodCallSite {
  uint32_t outputMap, argumentPlanes, resultPlanes, handleArguments;
  uint64_t resultSize, continuation;
  const uint8_t *planes;
};

inline NativeMethodCallSite
nativeMethodCallSite(const Image &image, uint32_t offset, bool task = false) {
  const uint8_t *data = image.data + image.constants + offset;
  return {read32(data),           read32(data + 4),
          read32(data + 8),       read32(data + 12),
          read64(data + 16),      task ? read64(data + 24) : 0,
          data + (task ? 32 : 24)};
}

inline uint32_t methodCallOutputMap(const Image &image,
                                    const Instruction &instruction) {
  return isNativeMethodCall(instruction)
             ? nativeMethodCallSite(image, instruction.auxiliary,
                                    isNativeTaskCall(instruction))
                   .outputMap
             : instruction.auxiliary;
}

bool parseImage(const talos_rt_design_bytecode_entry_v1 &entry, Image &image,
                bool inventoryOnly = false);
/// Validates the image tables and every function's metadata, layouts and
/// continuations; with `validateCode`, also every function's instructions.
/// A context validates instructions per function on first execution instead
/// (validateFunctionCode, through fastPlan in the interpreter).
bool validateImage(const Image &image, bool validateCode = true);
bool validateFunctionCode(const Image &image, uint32_t functionIndex,
                          std::vector<Instruction> *decoded = nullptr);
Function functionAt(const Image &image, uint32_t index);
Continuation continuationAt(const Image &image, uint64_t index);
IntrinsicSignature intrinsicAt(const Image &image, uint32_t index);
IntrinsicSite siteAt(const Image &image, uint32_t index);
CaptureRecord captureAt(const Image &image, uint64_t index);
/// In a validated image, each process has one contiguous row per argument.
std::pair<uint64_t, uint64_t> processCaptures(const Image &image,
                                              uint32_t functionIndex,
                                              const Function &function);
ConnectivityRecord connectivityAt(const Image &image, uint64_t index);
std::pair<uint32_t, uint32_t> operandAt(const Image &image, uint64_t index);
bool compatible(const Layout &left, const Layout &right);
bool bitcastCompatible(const Layout &left, const Layout &right);
bool validRegister(const Function &function, uint32_t index);
bool validMap(const Image &image, const Function &source,
              const Function &destination, uint64_t first, uint64_t count);
bool validIntrinsic(const Image &image, const Function &function,
                    uint32_t siteIndex);
bool loadValidatedImage(const talos_rt_design_bytecode_entry_v1 &entry,
                        talos_rt_context *context, Image &image,
                        bool inventoryOnly = false);
/// The validated image for `entry` without copying it: the context's cached
/// image when the entry names it, otherwise `storage` parsed and validated
/// (two-tier B2 Q7). Null when the image is invalid.
const Image *validatedImage(const talos_rt_design_bytecode_entry_v1 &entry,
                            talos_rt_context *context, Image &storage,
                            bool inventoryOnly = false);

} // namespace talos::designbytecode

#endif // TALOS_RUNTIME_LIB_DESIGNBYTECODEIMAGE_H
