//===- DesignBytecodeTest.cpp - Design bytecode/reflection tests ----------===//

#include "../lib/DesignBytecodeExecution.h"
#include "../lib/DesignBytecodeLogic.h"
#include "../lib/DesignBytecodeNets.h"
#include "../lib/PrivateEntries.h"
#include "../lib/ProcessShared.h"
#include "../lib/ProcessSignals.h"
#include "../lib/RuntimeInternal.h"
#include "../lib/SAIFInternal.h"
#include "../lib/VPIDesignForce.h"
#include "../lib/VPIHandleToken.h"
#include "../lib/VPIStaticChangeTarget.h"
#include "../lib/VPIValueChange.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"
#include "talos/Version.h"

#include "sv_vpi_user.h"
#include "vpi_user.h"
#include "gtest/gtest.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_set>
#include <vector>

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include "VPICallbackTestConfig.h"
#include <dlfcn.h>
#endif

namespace {

constexpr uint64_t kSemanticDirectorySize =
    talos::reflection::SemanticDirectoryLayout.size;

void put16(std::vector<uint8_t> &bytes, size_t offset, uint16_t value) {
  for (unsigned index = 0; index != 2; ++index)
    bytes[offset + index] = static_cast<uint8_t>(value >> (index * 8));
}

void put32(std::vector<uint8_t> &bytes, size_t offset, uint32_t value) {
  for (unsigned index = 0; index != 4; ++index)
    bytes[offset + index] = static_cast<uint8_t>(value >> (index * 8));
}

void put64(std::vector<uint8_t> &bytes, size_t offset, uint64_t value) {
  for (unsigned index = 0; index != 8; ++index)
    bytes[offset + index] = static_cast<uint8_t>(value >> (index * 8));
}

uint32_t designRecordKind(uint32_t physicalKind, uint32_t vpiKind) {
  return physicalKind | (vpiKind << 16);
}

uint16_t designRelationSource(uint16_t table, uint16_t vpiKind,
                              bool iterate = false) {
  return static_cast<uint16_t>((uint32_t{table} << 14) |
                               (iterate ? uint32_t{1} << 13 : 0) | vpiKind);
}

uint64_t get64(const std::vector<uint8_t> &bytes, size_t offset) {
  uint64_t value = 0;
  for (unsigned index = 0; index != 8; ++index)
    value |= uint64_t{bytes[offset + index]} << (index * 8);
  return value;
}

uint16_t get16(const std::vector<uint8_t> &bytes, size_t offset) {
  return static_cast<uint16_t>(bytes[offset] | (bytes[offset + 1] << 8));
}

uint32_t get32(const std::vector<uint8_t> &bytes, size_t offset) {
  uint32_t value = 0;
  for (unsigned index = 0; index != 4; ++index)
    value |= uint32_t{bytes[offset + index]} << (index * 8);
  return value;
}

uint64_t imageChecksum(const std::vector<uint8_t> &bytes) {
  uint64_t hash = talos_stable_image_checksum(bytes.data(), bytes.size(), 32);
  return hash;
}

uint64_t nameHash(std::string_view name) {
  uint64_t hash = UINT64_C(14695981039346656037);
  for (uint8_t value : name) {
    hash ^= value;
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

uint64_t appendHash(uint64_t hash, const void *data, size_t size) {
  const auto *bytes = static_cast<const uint8_t *>(data);
  for (size_t index = 0; index != size; ++index) {
    hash ^= bytes[index];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

uint64_t frameChecksum(const talos_rt_frame_layout_v1 &layout) {
  uint64_t hash = UINT64_C(14695981039346656037);
  hash = appendHash(hash, &layout.version, sizeof(layout.version));
  hash = appendHash(hash, &layout.flags, sizeof(layout.flags));
  hash = appendHash(hash, &layout.frame_size, sizeof(layout.frame_size));
  hash =
      appendHash(hash, &layout.frame_alignment, sizeof(layout.frame_alignment));
  hash = appendHash(hash, &layout.field_count, sizeof(layout.field_count));
  hash = appendHash(hash, &layout.continuation_count,
                    sizeof(layout.continuation_count));
  for (uint32_t index = 0; index != layout.field_count; ++index)
    hash =
        appendHash(hash, &layout.fields[index], sizeof(layout.fields[index]));
  for (uint32_t index = 0; index != layout.continuation_count; ++index)
    hash = appendHash(hash, &layout.continuations[index],
                      sizeof(layout.continuations[index]));
  return hash;
}

void instruction(std::vector<uint8_t> &bytes, size_t code, size_t index,
                 uint16_t opcode, uint16_t flags = 0, uint32_t destination = 0,
                 uint32_t source0 = 0, uint32_t source1 = 0,
                 uint32_t source2 = 0, uint32_t auxiliary = 0,
                 uint64_t immediate = 0) {
  size_t offset = code + index * TALOS_RT_DESIGN_BYTECODE_INSTRUCTION_SIZE;
  put16(bytes, offset, opcode);
  put16(bytes, offset + 2, flags);
  put32(bytes, offset + 4, destination);
  put32(bytes, offset + 8, source0);
  put32(bytes, offset + 12, source1);
  put32(bytes, offset + 16, source2);
  put32(bytes, offset + 20, auxiliary);
  put64(bytes, offset + 24, immediate);
}

// Layout tables (two-tier B4): a register's layout record is {u32 shape,
// u32 frame offset}, and shapes {u8 kind, u8 flags, u16 0, u32 width, u64 size,
// u64 auxiliary} follow the records. Test images give register i its own
// shape i, so a test can change one register's shape alone.
constexpr size_t layoutTableSize(size_t registers) { return registers * 32; }

/// Points the header at the shapes after `registers` layout records at
/// `layouts`.
void putShapeTable(std::vector<uint8_t> &bytes, size_t layouts,
                   size_t registers) {
  put64(bytes, 200, layouts + registers * 8);
  put64(bytes, 208, registers);
}

/// Writes register `index` of a table of `registers` records at `layouts`.
void putLayout(std::vector<uint8_t> &bytes, size_t layouts, size_t registers,
               size_t index, uint8_t kind, uint32_t width, uint64_t offset,
               uint64_t size, uint8_t flags = 0, uint64_t auxiliary = 0) {
  put32(bytes, layouts + index * 8, static_cast<uint32_t>(index));
  put32(bytes, layouts + index * 8 + 4, static_cast<uint32_t>(offset));
  size_t shape = layouts + registers * 8 + index * 24;
  bytes[shape] = kind;
  bytes[shape + 1] = flags;
  put32(bytes, shape + 4, width);
  put64(bytes, shape + 8, size);
  put64(bytes, shape + 16, auxiliary);
}

/// The shape and the layout record of register `index` in an image built
/// with one shape per register.
size_t shapeAt(const std::vector<uint8_t> &bytes, size_t index) {
  return get64(bytes, 200) + index * 24;
}
size_t layoutRecordAt(const std::vector<uint8_t> &bytes, size_t index) {
  return get64(bytes, 56) + index * 8;
}

std::vector<uint8_t> makeBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(1);
  constexpr size_t constantOffset = codeOffset + 3 * 32;
  constexpr size_t continuationOffset = constantOffset + 32;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 1);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 3);
  put64(bytes, 88, constantOffset);
  put64(bytes, 96, 0);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 32);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 3);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 1);
  put32(bytes, functionOffset + 48, 0);
  put32(bytes, functionOffset + 52, 0);
  put64(bytes, functionOffset + 56, 32);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  putShapeTable(bytes, layoutOffset, 1);
  putLayout(bytes, layoutOffset, 1, 0, TALOS_RT_DBREG_LOGIC, 65, 0, 32);

  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_STORE_FRAME, 0, 0, 0);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_TERMINATE);
  put64(bytes, constantOffset, UINT64_C(0xfedcba9876543210));
  put64(bytes, constantOffset + 8, 1);
  put64(bytes, constantOffset + 16, UINT64_C(0x00000000000000f0));
  put64(bytes, constantOffset + 24, 1);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

/// Four instructions: a 32-bit CONSTANT (fast path), a 65-bit CONSTANT (general
/// path), a 32-bit CONSTANT and TERMINATE.
std::vector<uint8_t> makeMixedPathBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(2);
  constexpr size_t constantOffset = codeOffset + 4 * 32;
  constexpr size_t continuationOffset = constantOffset + 48;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 2);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 4);
  put64(bytes, 88, constantOffset);
  put64(bytes, 96, 0);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 48);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 4);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 2);
  put32(bytes, functionOffset + 48, 0);
  put32(bytes, functionOffset + 52, 0);
  put64(bytes, functionOffset + 56, 48);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  putShapeTable(bytes, layoutOffset, 2);
  putLayout(bytes, layoutOffset, 2, 0, TALOS_RT_DBREG_LOGIC, 32, 0, 16);
  putLayout(bytes, layoutOffset, 2, 1, TALOS_RT_DBREG_LOGIC, 65, 16, 32);

  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_CONSTANT, 0, 1, 0, 0, 0, 0, 16);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_TERMINATE);
  put64(bytes, constantOffset, UINT64_C(0x12345678));
  put64(bytes, constantOffset + 8, 0);
  put64(bytes, constantOffset + 16, UINT64_C(0xfedcba9876543210));
  put64(bytes, constantOffset + 24, 1);
  put64(bytes, constantOffset + 32, 0);
  put64(bytes, constantOffset + 40, 0);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

/// Three 64-bit four-state constants, one bitwise SELECT of them, and a
/// canonical-frame store of the result: value plane at 0, unknown at 8.
std::vector<uint8_t> makeBitwiseSelectBytecode(const uint64_t (&planes)[6]) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
  constexpr size_t constantOffset = codeOffset + 6 * 32;
  constexpr size_t continuationOffset = constantOffset + 48;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 4);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 6);
  put64(bytes, 88, constantOffset);
  put64(bytes, 96, 0);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 48);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 6);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 4);
  put32(bytes, functionOffset + 48, 0);
  put32(bytes, functionOffset + 52, 0);
  put64(bytes, functionOffset + 56, 64);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  putShapeTable(bytes, layoutOffset, 4);
  for (uint32_t reg = 0; reg != 4; ++reg)
    putLayout(bytes, layoutOffset, 4, reg, TALOS_RT_DBREG_LOGIC, 64, reg * 16,
              16);
  // r0 condition, r1 true operand, r2 false operand, r3 result.
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_CONSTANT, 0, 1, 0, 0, 0, 0, 16);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 2, 0, 0, 0, 0, 32);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_SELECT,
              TALOS_RT_DB_SELECT_BITWISE, 3, 1, 2, 0);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_STORE_FRAME, 0, 0, 3, 0, 0, 0,
              0);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_TERMINATE);
  for (size_t plane = 0; plane != 6; ++plane)
    put64(bytes, constantOffset + plane * 8, planes[plane]);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

/// Wide constants and canonical-frame transfers (two-tier B3): a masked
/// 65-bit four-state constant and a 384-bit two-state constant stored to the
/// canonical frame and loaded back (the two-state load narrower than its
/// register), a 65-bit constant whose final limbs carry bits above its width,
/// which only the general path masks, and a 20-byte four-state transfer with
/// a 24-byte plane displacement loaded into a pre-filled 128-bit register.
std::vector<uint8_t> makeWideTransferBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(6);
  constexpr size_t constantOffset = codeOffset + 12 * 32;
  constexpr size_t continuationOffset = constantOffset + 144;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 6);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 12);
  put64(bytes, 88, constantOffset);
  put64(bytes, 96, 0);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 144);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 12);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 6);
  put32(bytes, functionOffset + 48, 0);
  put32(bytes, functionOffset + 52, 0);
  put64(bytes, functionOffset + 56, 224);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  putShapeTable(bytes, layoutOffset, 6);
  putLayout(bytes, layoutOffset, 6, 0, TALOS_RT_DBREG_LOGIC, 65, 0, 32);
  putLayout(bytes, layoutOffset, 6, 1, TALOS_RT_DBREG_BITS, 384, 32, 48);
  putLayout(bytes, layoutOffset, 6, 2, TALOS_RT_DBREG_LOGIC, 65, 80, 32);
  putLayout(bytes, layoutOffset, 6, 3, TALOS_RT_DBREG_BITS, 384, 112, 48);
  putLayout(bytes, layoutOffset, 6, 4, TALOS_RT_DBREG_LOGIC, 65, 160, 32);
  putLayout(bytes, layoutOffset, 6, 5, TALOS_RT_DBREG_LOGIC, 128, 192, 32);

  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_CONSTANT, 0, 1, 0, 0, 0, 0, 32);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_STORE_FRAME, 0, 0, 0, 0, 0, 0,
              0);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_STORE_FRAME, 0, 0, 1, 0, 0, 0,
              32);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_LOAD_FRAME, 0, 2, 0, 0, 0, 0,
              0);
  // r3 holds the 384-bit constant before the narrower load must zero it.
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_CONSTANT, 0, 3, 0, 0, 0, 0, 32);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_LOAD_FRAME, 0, 3, 0, 0, 0, 40,
              32);
  instruction(bytes, codeOffset, 7, TALOS_RT_DB_CONSTANT, 0, 4, 0, 0, 0, 0, 80);
  // 10 bytes per plane, the unknown plane 24 bytes after the value plane.
  instruction(bytes, codeOffset, 8, TALOS_RT_DB_STORE_FRAME, 0, 0, 0, 24, 0, 20,
              80);
  instruction(bytes, codeOffset, 9, TALOS_RT_DB_CONSTANT, 0, 5, 0, 0, 0, 0,
              112);
  instruction(bytes, codeOffset, 10, TALOS_RT_DB_LOAD_FRAME, 0, 5, 0, 24, 0, 20,
              80);
  instruction(bytes, codeOffset, 11, TALOS_RT_DB_TERMINATE);
  // 65-bit four-state: value {lo, 1}, unknown {0xf0, 1}.
  put64(bytes, constantOffset, UINT64_C(0xfedcba9876543210));
  put64(bytes, constantOffset + 8, 1);
  put64(bytes, constantOffset + 16, 0xf0);
  put64(bytes, constantOffset + 24, 1);
  for (uint64_t limb = 0; limb != 6; ++limb)
    put64(bytes, constantOffset + 32 + limb * 8,
          UINT64_C(0x0101010101010101) * (limb + 1));
  // Bits above 65 in both planes' final limbs.
  put64(bytes, constantOffset + 80, 7);
  put64(bytes, constantOffset + 88, UINT64_C(0xff03));
  put64(bytes, constantOffset + 96, 9);
  put64(bytes, constantOffset + 104, UINT64_C(0xff02));
  // 128-bit all-ones four-state fill.
  for (uint64_t limb = 0; limb != 4; ++limb)
    put64(bytes, constantOffset + 112 + limb * 8, UINT64_MAX);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

/// A function above the initialization analysis's 2,000-instruction bound
/// whose last instruction, a scalar CONSTANT, falls off its end: NOPs, then
/// the CONSTANT.
std::vector<uint8_t> makeFallOffBytecode() {
  constexpr size_t count = 2001;
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(1);
  constexpr size_t constantOffset = codeOffset + count * 32;
  constexpr size_t continuationOffset = constantOffset + 16;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 1);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, count);
  put64(bytes, 88, constantOffset);
  put64(bytes, 96, 0);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 16);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, count);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 1);
  put32(bytes, functionOffset + 48, 0);
  put32(bytes, functionOffset + 52, 0);
  put64(bytes, functionOffset + 56, 16);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  putShapeTable(bytes, layoutOffset, 1);
  putLayout(bytes, layoutOffset, 1, 0, TALOS_RT_DBREG_LOGIC, 32, 0, 16);
  for (size_t index = 0; index + 1 != count; ++index)
    instruction(bytes, codeOffset, index, TALOS_RT_DB_NOP);
  instruction(bytes, codeOffset, count - 1, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0,
              0, 0);
  put64(bytes, constantOffset, UINT64_C(0x12345678));
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

/// Block-argument copies on jumps and branches (two-tier B3): a branch not
/// taken (no copies), a taken branch swapping two registers, a jump with a
/// three-copy run reading a register it also writes, and a jump rotating three
/// 96-byte registers (288 bytes, beyond the fast snapshot).
std::vector<uint8_t> makeBlockCopyBytecode() {
  constexpr size_t count = 16;
  constexpr uint32_t pairs[][2] = {{0, 1}, {1, 1}, {0, 1}, {1, 0}, {0, 1},
                                   {1, 0}, {4, 0}, {5, 6}, {6, 7}, {7, 5},
                                   {4, 0}, {0, 0}, {4, 1}, {4, 4}};
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(9);
  constexpr size_t operandOffset = codeOffset + count * 32;
  constexpr size_t constantOffset = operandOffset + sizeof(pairs);
  constexpr size_t continuationOffset = constantOffset + 352;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 9);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, count);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, std::size(pairs));
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 352);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, count);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 9);
  put32(bytes, functionOffset + 48, 0);
  put32(bytes, functionOffset + 52, 0);
  put64(bytes, functionOffset + 56, 368);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  putShapeTable(bytes, layoutOffset, 9);
  putLayout(bytes, layoutOffset, 9, 0, TALOS_RT_DBREG_LOGIC, 32, 0, 16);
  putLayout(bytes, layoutOffset, 9, 1, TALOS_RT_DBREG_LOGIC, 32, 16, 16);
  putLayout(bytes, layoutOffset, 9, 2, TALOS_RT_DBREG_BITS, 1, 32, 8);
  putLayout(bytes, layoutOffset, 9, 3, TALOS_RT_DBREG_BITS, 1, 40, 8);
  putLayout(bytes, layoutOffset, 9, 4, TALOS_RT_DBREG_LOGIC, 32, 48, 16);
  putLayout(bytes, layoutOffset, 9, 5, TALOS_RT_DBREG_BITS, 768, 64, 96);
  putLayout(bytes, layoutOffset, 9, 6, TALOS_RT_DBREG_BITS, 768, 160, 96);
  putLayout(bytes, layoutOffset, 9, 7, TALOS_RT_DBREG_BITS, 768, 256, 96);

  putLayout(bytes, layoutOffset, 9, 8, TALOS_RT_DBREG_LOGIC, 1, 352, 16);

  for (size_t index = 0; index != std::size(pairs); ++index) {
    put32(bytes, operandOffset + index * 8, pairs[index][0]);
    put32(bytes, operandOffset + index * 8 + 4, pairs[index][1]);
  }
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_CONSTANT, 0, 1, 0, 0, 0, 0, 16);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 2, 0, 0, 0, 0, 32);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_CONSTANT, 0, 3, 0, 0, 0, 0, 40);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_CONSTANT, 0, 5, 0, 0, 0, 0, 48);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_CONSTANT, 0, 6, 0, 0, 0, 0,
              144);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_CONSTANT, 0, 7, 0, 0, 0, 0,
              240);
  instruction(bytes, codeOffset, 7, TALOS_RT_DB_CONSTANT, 0, 8, 0, 0, 0, 0,
              336);
  // Not taken: no copy, no jump to the early TERMINATE.
  instruction(bytes, codeOffset, 8, TALOS_RT_DB_BRANCH, 0, 3, 0, 2, 0, 0, 15);
  instruction(bytes, codeOffset, 9, TALOS_RT_DB_BRANCH, 0, 2, 2, 2, 0, 0, 10);
  instruction(bytes, codeOffset, 10, TALOS_RT_DB_JUMP, 0, 0, 4, 3, 0, 0, 11);
  instruction(bytes, codeOffset, 11, TALOS_RT_DB_JUMP, 0, 0, 7, 3, 0, 0, 12);
  // An X condition is taken (one copy); a run of only a self-copy.
  instruction(bytes, codeOffset, 12, TALOS_RT_DB_BRANCH, 0, 8, 10, 1, 0, 0, 13);
  instruction(bytes, codeOffset, 13, TALOS_RT_DB_JUMP, 0, 0, 11, 1, 0, 0, 14);
  // The last copy restores the snapshot of r4 after r4 <- r1.
  instruction(bytes, codeOffset, 14, TALOS_RT_DB_JUMP, 0, 0, 12, 2, 0, 0, 15);
  instruction(bytes, codeOffset, 15, TALOS_RT_DB_TERMINATE);
  put64(bytes, constantOffset, 0x11);
  put64(bytes, constantOffset + 16, 0x22);
  put64(bytes, constantOffset + 32, 1);
  for (uint64_t limb = 0; limb != 12; ++limb) {
    put64(bytes, constantOffset + 48 + limb * 8, 0x0500 + limb);
    put64(bytes, constantOffset + 144 + limb * 8, 0x0600 + limb);
    put64(bytes, constantOffset + 240 + limb * 8, 0x0700 + limb);
  }
  put64(bytes, constantOffset + 344, 1);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeDynamicScanIntrinsicBytecode(uint32_t intrinsicID) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(3);
  constexpr size_t operandOffset = codeOffset + 2 * 32;
  constexpr size_t continuationOffset = operandOffset + 14 * 8;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  constexpr size_t siteOffset = intrinsicOffset + 16;
  std::vector<uint8_t> bytes(siteOffset + 16, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 3);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 2);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, 14);
  put64(bytes, 104, continuationOffset);
  put64(bytes, 112, 0);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, intrinsicOffset);
  put64(bytes, 144, 1);
  put64(bytes, 152, siteOffset);
  put64(bytes, 160, 1);
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 24, 2);
  put64(bytes, functionOffset + 40, 3);
  put32(bytes, functionOffset + 48, 3);
  put64(bytes, functionOffset + 56, 24);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 0);
  putShapeTable(bytes, layoutOffset, 3);
  auto layout = [&](size_t index, uint8_t kind, uint32_t width,
                    uint64_t offset) {
    putLayout(bytes, layoutOffset, 3, index, kind, width, offset, 8);
  };
  layout(0, TALOS_RT_DBREG_STRING, 64, 0);
  layout(1, TALOS_RT_DBREG_BITS, 32, 8);
  layout(2, TALOS_RT_DBREG_BITS, 64, 16);
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_INTRINSIC);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_RETURN);

  std::vector<uint32_t> inputs;
  std::vector<uint32_t> outputs;
  if (intrinsicID == TALOS_RT_INTRINSIC_V1_STRING_SCAN_DYNAMIC) {
    inputs = {0, 1, 0, 1, 1, 2, 2, 2, 2};
    outputs = {0, 1, 1, 1, 1};
  } else if (intrinsicID == TALOS_RT_INTRINSIC_V1_FILE_SCAN_DYNAMIC) {
    inputs = {1, 0, 1, 1, 2, 2, 2, 2};
    outputs = {0, 1, 1, 1, 1};
  } else {
    inputs = {0, 1, 2, 2, 2};
    outputs = {1};
  }
  for (size_t index = 0; index != inputs.size(); ++index)
    put32(bytes, operandOffset + index * 8 + 4, inputs[index]);
  for (size_t index = 0; index != outputs.size(); ++index)
    put32(bytes, operandOffset + (inputs.size() + index) * 8, outputs[index]);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put32(bytes, intrinsicOffset, intrinsicID);
  put32(bytes, intrinsicOffset + 4, inputs.size());
  put32(bytes, intrinsicOffset + 8, outputs.size());
  put32(bytes, siteOffset, 0);
  put32(bytes, siteOffset + 4, 0);
  put32(bytes, siteOffset + 8, inputs.size());
  put32(bytes, siteOffset + 12, outputs.size());
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeComparisonBytecode(uint8_t resultKind,
                                            uint16_t comparisonKind) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(3);
  constexpr size_t continuationOffset = codeOffset + 2 * 32;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 3);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 2);
  put64(bytes, 88, continuationOffset);
  put64(bytes, 104, continuationOffset);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 2);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 3);
  put32(bytes, functionOffset + 48, 2);
  put32(bytes, functionOffset + 52, 0);
  uint64_t resultSize =
      resultKind == TALOS_RT_DBREG_LOGIC ? uint64_t{16} : uint64_t{8};
  put64(bytes, functionOffset + 56, 32 + resultSize);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);

  putShapeTable(bytes, layoutOffset, 3);
  for (unsigned index = 0; index != 2; ++index)
    putLayout(bytes, layoutOffset, 3, index, TALOS_RT_DBREG_LOGIC, 1,
              index * 16, 16);
  putLayout(bytes, layoutOffset, 3, 2, resultKind, 1, 32, resultSize);

  instruction(bytes, codeOffset, 0, TALOS_RT_DB_COMPARE, comparisonKind, 2, 0,
              1);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_RETURN);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeInitializationBoundaryBytecode(bool invalidJoin) {
  constexpr uint64_t registerCount = 66;
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t layoutSize = layoutTableSize(registerCount);
  constexpr size_t codeOffset = layoutOffset + layoutSize;
  const size_t instructionCount = invalidJoin ? 6 : 4;
  const size_t operandOffset = codeOffset + instructionCount * 32;
  const size_t operandCount = invalidJoin ? 0 : 3;
  const size_t constantOffset = operandOffset + operandCount * 8;
  const size_t continuationOffset = constantOffset + 32;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, registerCount);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, instructionCount);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, operandCount);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 32);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, instructionCount);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, registerCount);
  put32(bytes, functionOffset + 48, 1);
  put32(bytes, functionOffset + 52, invalidJoin ? 0 : 3);
  put64(bytes, functionOffset + 56, registerCount * 8);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);

  putShapeTable(bytes, layoutOffset, registerCount);
  for (uint64_t index = 0; index != registerCount; ++index)
    putLayout(bytes, layoutOffset, registerCount, index, TALOS_RT_DBREG_BITS, 1,
              index * 8, 8);

  if (invalidJoin) {
    instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 63);
    instruction(bytes, codeOffset, 1, TALOS_RT_DB_BRANCH, 0, 0, 0, 0, 0, 4);
    instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 64);
    instruction(bytes, codeOffset, 3, TALOS_RT_DB_JUMP, 0, 0, 0, 0, 0, 4);
    instruction(bytes, codeOffset, 4, TALOS_RT_DB_MOVE, 0, 65, 64);
    instruction(bytes, codeOffset, 5, TALOS_RT_DB_RETURN);
  } else {
    instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 63);
    instruction(bytes, codeOffset, 1, TALOS_RT_DB_CONSTANT, 0, 64);
    instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 65);
    instruction(bytes, codeOffset, 3, TALOS_RT_DB_RETURN, 0, 0, 0, 3);
    put32(bytes, operandOffset, 1);
    put32(bytes, operandOffset + 4, 63);
    put32(bytes, operandOffset + 8, 2);
    put32(bytes, operandOffset + 12, 64);
    put32(bytes, operandOffset + 16, 3);
    put32(bytes, operandOffset + 20, 65);
  }
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeObserverBytecode(uint8_t resultKind) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(2);
  constexpr size_t operandOffset = codeOffset + 2 * 32;
  constexpr size_t constantOffset = operandOffset + 8;
  constexpr size_t continuationOffset = constantOffset + 32;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 2);
  putShapeTable(bytes, layoutOffset, 2);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 2);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, 1);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 32);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 7);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 2);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 2);
  put32(bytes, functionOffset + 48, 1);
  put32(bytes, functionOffset + 52, 1);
  put64(bytes, functionOffset + 56, 64);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 0);

  putLayout(bytes, layoutOffset, 2, 0, TALOS_RT_DBREG_HANDLE, 256, 0, 32);
  putLayout(bytes, layoutOffset, 2, 1, resultKind, 256, 32, 32);

  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 1);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_RETURN, 0, 0, 0, 1);
  put32(bytes, operandOffset, 1);
  put32(bytes, operandOffset + 4, 1);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeImportBytecode(uint32_t importID) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(2);
  constexpr size_t operandOffset = codeOffset + 4 * 32;
  constexpr size_t constantOffset = operandOffset + 2 * 8;
  constexpr size_t continuationOffset = constantOffset + 32;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  constexpr size_t siteOffset = intrinsicOffset + 16;
  std::vector<uint8_t> bytes(siteOffset + 16, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 2);
  putShapeTable(bytes, layoutOffset, 2);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 4);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, 2);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 32);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, intrinsicOffset);
  put64(bytes, 144, 1);
  put64(bytes, 152, siteOffset);
  put64(bytes, 160, 1);
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 4);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 2);
  put64(bytes, functionOffset + 56, 64);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  for (size_t index = 0; index != 2; ++index) {
    putLayout(bytes, layoutOffset, 2, index, TALOS_RT_DBREG_LOGIC, 65,
              index * 32, 32);
  }
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_STORE_FRAME, 0, 0, 1);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_TERMINATE);
  // Input register zero, then output register one.
  put32(bytes, operandOffset + 4, 0);
  put32(bytes, operandOffset + 8, 1);
  put64(bytes, constantOffset, UINT64_C(0xfedcba9876543210));
  put64(bytes, constantOffset + 8, 1);
  put64(bytes, constantOffset + 16, UINT64_C(0x30));
  put64(bytes, constantOffset + 24, 1);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_IMPORT);
  put32(bytes, intrinsicOffset + 4, 1);
  put32(bytes, intrinsicOffset + 8, 1);
  put32(bytes, intrinsicOffset + 12, importID);
  put32(bytes, siteOffset, 0);
  put32(bytes, siteOffset + 4, 0);
  put32(bytes, siteOffset + 8, 1);
  put32(bytes, siteOffset + 12, 1);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeRandomSolveProgram(bool solveBefore) {
  constexpr size_t instructionCount = 2;
  size_t metadataSize = solveBefore ? TALOS_RT_RANDOM_SOLVE_EDGE_HEADER_SIZE +
                                          TALOS_RT_RANDOM_SOLVE_EDGE_SIZE
                                    : 0;
  std::vector<uint8_t> bytes(
      TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE +
          instructionCount * TALOS_RT_RANDOM_INSTRUCTION_SIZE + metadataSize,
      0);
  put32(bytes, 0, TALOS_RT_RANDOM_PROGRAM_MAGIC);
  put16(bytes, 4, TALOS_RT_RANDOM_PROGRAM_VERSION);
  put16(bytes, 6, TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE);
  put32(bytes, 8, 2);
  put32(bytes, 12, instructionCount);
  put32(bytes, 16, 0);
  put32(bytes, 20, solveBefore ? TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE : 0);

  size_t instruction = TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE;
  bytes[instruction] = TALOS_RT_RANDOM_PUSH_LITERAL_V1;
  bytes[instruction + 1] = 1;
  put64(bytes, instruction + 8, 1);
  instruction += TALOS_RT_RANDOM_INSTRUCTION_SIZE;
  bytes[instruction] = TALOS_RT_RANDOM_END_HARD_V1;
  bytes[instruction + 1] = 1;
  put32(bytes, instruction + 4, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);

  if (solveBefore) {
    size_t edge = instruction + TALOS_RT_RANDOM_INSTRUCTION_SIZE;
    put32(bytes, edge, 1);
    edge += TALOS_RT_RANDOM_SOLVE_EDGE_HEADER_SIZE;
    put64(bytes, edge, 1);
    put64(bytes, edge + 8, 2);
    put32(bytes, edge + 16, TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);
  }
  return bytes;
}

std::vector<uint8_t> makeRandomSolveBytecode(bool stateful, uint64_t rngState,
                                             uint64_t rngIncrement) {
  std::vector<uint8_t> program = makeRandomSolveProgram(stateful);
  uint32_t inputCount = stateful ? 7 : 5;
  uint32_t outputCount = stateful ? 3 : 2;
  uint32_t registerCount = inputCount + outputCount;
  uint32_t instructionCount = inputCount + 1 + outputCount + 1;
  uint32_t operandCount = inputCount + outputCount;

  size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  size_t layoutOffset = functionOffset + 96;
  size_t codeOffset = layoutOffset + layoutTableSize(registerCount);
  size_t operandOffset = codeOffset + instructionCount * 32;
  size_t constantOffset = operandOffset + operandCount * 8;
  size_t programOffset = 16 + (inputCount - 1) * 8;
  size_t constantSize = (programOffset + program.size() + 7) & ~size_t{7};
  size_t continuationOffset = constantOffset + constantSize;
  size_t intrinsicOffset = continuationOffset + 24;
  size_t siteOffset = intrinsicOffset + 16;
  std::vector<uint8_t> bytes(siteOffset + 16, 0);

  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, registerCount);
  putShapeTable(bytes, layoutOffset, registerCount);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, instructionCount);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, operandCount);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, constantSize);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, intrinsicOffset);
  put64(bytes, 144, 1);
  put64(bytes, 152, siteOffset);
  put64(bytes, 160, 1);
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 24, instructionCount);
  put64(bytes, functionOffset + 40, registerCount);
  put64(bytes, functionOffset + 56, 16 + (registerCount - 1) * 8);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  putLayout(bytes, layoutOffset, registerCount, 0, TALOS_RT_DBREG_BYTES, 128, 0,
            16);
  uint32_t successRegister = inputCount + 1;
  for (uint32_t reg = 1; reg != registerCount; ++reg) {
    putLayout(bytes, layoutOffset, registerCount, reg, TALOS_RT_DBREG_BITS,
              reg == successRegister ? 1 : 64, 16 + (reg - 1) * 8, 8);
  }

  for (uint32_t reg = 0; reg != inputCount; ++reg) {
    uint64_t constant = reg == 0 ? 0 : 16 + (reg - 1) * 8;
    instruction(bytes, codeOffset, reg, TALOS_RT_DB_CONSTANT, 0, reg, 0, 0, 0,
                0, constant);
  }
  uint32_t pc = inputCount;
  instruction(bytes, codeOffset, pc++, TALOS_RT_DB_INTRINSIC);
  for (uint32_t output = 0; output != outputCount; ++output)
    instruction(bytes, codeOffset, pc++, TALOS_RT_DB_STORE_FRAME, 0, 0,
                inputCount + output, 0, 0, 0, output * 8);
  instruction(bytes, codeOffset, pc, TALOS_RT_DB_TERMINATE);

  for (uint32_t input = 0; input != inputCount; ++input)
    put32(bytes, operandOffset + input * 8 + 4, input);
  for (uint32_t output = 0; output != outputCount; ++output)
    put32(bytes, operandOffset + (inputCount + output) * 8,
          inputCount + output);

  put64(bytes, constantOffset, programOffset);
  put64(bytes, constantOffset + 8, program.size());
  std::array<uint64_t, 6> scalarInputs{{0, 3, 0, 4, rngState, rngIncrement}};
  for (uint32_t input = 1; input != inputCount; ++input)
    put64(bytes, constantOffset + 16 + (input - 1) * 8,
          scalarInputs[input - 1]);
  std::copy(program.begin(), program.end(),
            bytes.begin() + constantOffset + programOffset);

  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put32(bytes, intrinsicOffset,
        stateful ? TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE_STATE
                 : TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE);
  put32(bytes, intrinsicOffset + 4, inputCount);
  put32(bytes, intrinsicOffset + 8, outputCount);
  put32(bytes, siteOffset, 0);
  put32(bytes, siteOffset + 4, 0);
  put32(bytes, siteOffset + 8, inputCount);
  put32(bytes, siteOffset + 12, outputCount);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeRandomSolveWideBytecode() {
  constexpr uint32_t inputCount = 7;
  constexpr uint32_t outputCount = 3;
  constexpr uint32_t registerCount = inputCount + outputCount;
  constexpr uint32_t instructionCount = inputCount + 1 + outputCount + 1;
  constexpr uint32_t operandCount = inputCount + outputCount;

  constexpr uint32_t programInstructionCount = 4;
  std::vector<uint8_t> program(TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE_V2 +
                                   programInstructionCount *
                                       TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2 +
                                   2 * sizeof(uint64_t),
                               0);
  put32(program, 0, TALOS_RT_RANDOM_PROGRAM_MAGIC);
  put16(program, 4, TALOS_RT_RANDOM_PROGRAM_VERSION_V2);
  put16(program, 6, TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE_V2);
  put32(program, 8, 65);
  put32(program, 12, programInstructionCount);
  put32(program, 24, 2);
  size_t programInstruction = TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE_V2;
  program[programInstruction] = TALOS_RT_RANDOM_PUSH_VARIABLE_V1;
  put32(program, programInstruction + 4, 65);
  programInstruction += TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2;
  program[programInstruction] = TALOS_RT_RANDOM_PUSH_LITERAL_V1;
  put32(program, programInstruction + 4, 65);
  programInstruction += TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2;
  program[programInstruction] = TALOS_RT_RANDOM_EQ_V1;
  put32(program, programInstruction + 4, 1);
  programInstruction += TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2;
  program[programInstruction] = TALOS_RT_RANDOM_END_HARD_V1;
  put32(program, programInstruction + 4, 1);
  put32(program, programInstruction + 8,
        TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);
  size_t literalOffset =
      TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE_V2 +
      programInstructionCount * TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2;
  put64(program, literalOffset, 5);
  put64(program, literalOffset + 8, 1);

  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(registerCount);
  constexpr size_t operandOffset = codeOffset + instructionCount * 32;
  constexpr size_t constantOffset = operandOffset + operandCount * 8;
  constexpr size_t programOffset = 80;
  size_t constantSize = (programOffset + program.size() + 7) & ~size_t{7};
  size_t continuationOffset = constantOffset + constantSize;
  size_t intrinsicOffset = continuationOffset + 24;
  size_t siteOffset = intrinsicOffset + 16;
  std::vector<uint8_t> bytes(siteOffset + 16, 0);

  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, registerCount);
  putShapeTable(bytes, layoutOffset, registerCount);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, instructionCount);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, operandCount);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, constantSize);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, intrinsicOffset);
  put64(bytes, 144, 1);
  put64(bytes, 152, siteOffset);
  put64(bytes, 160, 1);
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 24, instructionCount);
  put64(bytes, functionOffset + 40, registerCount);
  put64(bytes, functionOffset + 56, 112);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  constexpr std::array<uint32_t, registerCount> widths{128, 65, 65, 64, 64,
                                                       64,  64, 65, 1,  64};
  constexpr std::array<uint64_t, registerCount> offsets{0,  16, 32, 48, 56,
                                                        64, 72, 80, 96, 104};
  constexpr std::array<uint64_t, registerCount> extents{16, 16, 16, 8, 8,
                                                        8,  8,  16, 8, 8};
  for (uint32_t reg = 0; reg != registerCount; ++reg) {
    putLayout(bytes, layoutOffset, registerCount, reg,
              reg == 0 ? TALOS_RT_DBREG_BYTES : TALOS_RT_DBREG_BITS,
              widths[reg], offsets[reg], extents[reg]);
  }

  constexpr std::array<uint64_t, inputCount> constants{0,  16, 32, 48,
                                                       56, 64, 72};
  for (uint32_t reg = 0; reg != inputCount; ++reg)
    instruction(bytes, codeOffset, reg, TALOS_RT_DB_CONSTANT, 0, reg, 0, 0, 0,
                0, constants[reg]);
  uint32_t pc = inputCount;
  instruction(bytes, codeOffset, pc++, TALOS_RT_DB_INTRINSIC);
  constexpr std::array<uint64_t, outputCount> frameOffsets{0, 16, 24};
  for (uint32_t output = 0; output != outputCount; ++output)
    instruction(bytes, codeOffset, pc++, TALOS_RT_DB_STORE_FRAME, 0, 0,
                inputCount + output, 0, 0, 0, frameOffsets[output]);
  instruction(bytes, codeOffset, pc, TALOS_RT_DB_TERMINATE);

  for (uint32_t input = 0; input != inputCount; ++input)
    put32(bytes, operandOffset + input * 8 + 4, input);
  for (uint32_t output = 0; output != outputCount; ++output)
    put32(bytes, operandOffset + (inputCount + output) * 8,
          inputCount + output);

  put64(bytes, constantOffset, programOffset);
  put64(bytes, constantOffset + 8, program.size());
  put64(bytes, constantOffset + 16, 0);
  put64(bytes, constantOffset + 24, 1);
  put64(bytes, constantOffset + 32, 7);
  put64(bytes, constantOffset + 40, 0);
  put64(bytes, constantOffset + 48, 0);
  put64(bytes, constantOffset + 56, 8);
  put64(bytes, constantOffset + 64, 73);
  put64(bytes, constantOffset + 72, 5);
  std::copy(program.begin(), program.end(),
            bytes.begin() + constantOffset + programOffset);

  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE_WIDE_STATE);
  put32(bytes, intrinsicOffset + 4, inputCount);
  put32(bytes, intrinsicOffset + 8, outputCount);
  put32(bytes, siteOffset, 0);
  put32(bytes, siteOffset + 4, 0);
  put32(bytes, siteOffset + 8, inputCount);
  put32(bytes, siteOffset + 12, outputCount);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeRandomCycleBytecode(uint64_t key, uint64_t position,
                                             uint64_t width) {
  constexpr uint32_t inputCount = 3;
  constexpr uint32_t outputCount = 2;
  constexpr uint32_t registerCount = inputCount + outputCount;
  constexpr uint32_t instructionCount = inputCount + 1 + outputCount + 1;
  constexpr uint32_t operandCount = inputCount + outputCount;
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(registerCount);
  constexpr size_t operandOffset = codeOffset + instructionCount * 32;
  constexpr size_t constantOffset = operandOffset + operandCount * 8;
  constexpr size_t constantSize = inputCount * 8;
  constexpr size_t continuationOffset = constantOffset + constantSize;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  constexpr size_t siteOffset = intrinsicOffset + 16;
  std::vector<uint8_t> bytes(siteOffset + 16, 0);

  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, registerCount);
  putShapeTable(bytes, layoutOffset, registerCount);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, instructionCount);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, operandCount);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, constantSize);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, intrinsicOffset);
  put64(bytes, 144, 1);
  put64(bytes, 152, siteOffset);
  put64(bytes, 160, 1);
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 24, instructionCount);
  put64(bytes, functionOffset + 40, registerCount);
  put64(bytes, functionOffset + 56, registerCount * 8);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  for (uint32_t reg = 0; reg != registerCount; ++reg) {
    putLayout(bytes, layoutOffset, registerCount, reg, TALOS_RT_DBREG_BITS, 64,
              reg * 8, 8);
  }

  for (uint32_t reg = 0; reg != inputCount; ++reg)
    instruction(bytes, codeOffset, reg, TALOS_RT_DB_CONSTANT, 0, reg, 0, 0, 0,
                0, reg * 8);
  uint32_t pc = inputCount;
  instruction(bytes, codeOffset, pc++, TALOS_RT_DB_INTRINSIC);
  for (uint32_t output = 0; output != outputCount; ++output)
    instruction(bytes, codeOffset, pc++, TALOS_RT_DB_STORE_FRAME, 0, 0,
                inputCount + output, 0, 0, 0, output * 8);
  instruction(bytes, codeOffset, pc, TALOS_RT_DB_TERMINATE);

  for (uint32_t input = 0; input != inputCount; ++input)
    put32(bytes, operandOffset + input * 8 + 4, input);
  for (uint32_t output = 0; output != outputCount; ++output)
    put32(bytes, operandOffset + (inputCount + output) * 8,
          inputCount + output);
  put64(bytes, constantOffset, key);
  put64(bytes, constantOffset + 8, position);
  put64(bytes, constantOffset + 16, width);

  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);
  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_RANDOM_CYCLE_NEXT);
  put32(bytes, intrinsicOffset + 4, inputCount);
  put32(bytes, intrinsicOffset + 8, outputCount);
  put32(bytes, siteOffset, 0);
  put32(bytes, siteOffset + 4, 0);
  put32(bytes, siteOffset + 8, inputCount);
  put32(bytes, siteOffset + 12, outputCount);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

struct ImportObservation {
  uint32_t calls = 0;
};

talos_rt_status importedLogic(talos_rt_context *, uint32_t importID,
                              const talos_rt_import_input_v1 *inputs,
                              uint32_t inputCount,
                              talos_rt_import_output_v1 *outputs,
                              uint32_t outputCount, void *userData) {
  auto *observation = static_cast<ImportObservation *>(userData);
  ++observation->calls;
  EXPECT_NE(importID, 0u);
  EXPECT_EQ(inputCount, 1u);
  EXPECT_EQ(outputCount, 1u);
  EXPECT_EQ(inputs[0].kind, TALOS_RT_DBREG_LOGIC);
  EXPECT_EQ(inputs[0].bit_width, 65u);
  EXPECT_EQ(inputs[0].limb_count, 2u);
  EXPECT_EQ(outputs[0].kind, TALOS_RT_DBREG_LOGIC);
  EXPECT_EQ(outputs[0].bit_width, 65u);
  outputs[0].value[0] = inputs[0].value[0] ^ UINT64_C(0xffff);
  outputs[0].value[1] = UINT64_MAX;
  outputs[0].unknown[0] = inputs[0].unknown[0];
  outputs[0].unknown[1] = UINT64_MAX;
  return TALOS_RT_OK;
}

std::vector<uint8_t> makeSchedulerBytecode(uint64_t stateHandle = 0,
                                           uint64_t eventHandle = 7) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
  constexpr size_t operandOffset = codeOffset + 7 * 32;
  constexpr size_t constantOffset = operandOffset + 4 * 8;
  constexpr size_t continuationOffset = constantOffset + 56;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  constexpr size_t siteOffset = intrinsicOffset + 2 * 16;
  constexpr size_t stateOffset = siteOffset + 2 * 16;
  std::vector<uint8_t> bytes(stateOffset, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 4);
  putShapeTable(bytes, layoutOffset, 4);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 7);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, 4);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 56);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, intrinsicOffset);
  put64(bytes, 144, 2);
  put64(bytes, 152, siteOffset);
  put64(bytes, 160, 2);
  put64(bytes, 168, stateOffset);
  put64(bytes, 176, 0);
  put64(bytes, 184, stateOffset);

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 7);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 4);
  put32(bytes, functionOffset + 48, 0);
  put32(bytes, functionOffset + 52, 0);
  put64(bytes, functionOffset + 56, 88);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  auto layout = [&](size_t index, uint8_t kind, uint32_t width, uint64_t offset,
                    uint64_t size) {
    putLayout(bytes, layoutOffset, 4, index, kind, width, offset, size);
  };
  layout(0, TALOS_RT_DBREG_LOGIC, 8, 0, 16);
  layout(1, TALOS_RT_DBREG_HANDLE, 256, 16, 32);
  layout(2, TALOS_RT_DBREG_BITS, 64, 48, 8);
  layout(3, TALOS_RT_DBREG_HANDLE, 256, 56, 32);

  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_MAKE_HANDLE, 0, 1,
              TALOS_RT_DESCRIPTOR_STORAGE, 8, 0, 0, stateHandle);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 2, 0, 0, 0, 0, 16);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 0);
  if (eventHandle == UINT64_MAX)
    instruction(bytes, codeOffset, 4, TALOS_RT_DB_CONSTANT, 0, 3, 0, 0, 0, 0,
                24);
  else
    instruction(bytes, codeOffset, 4, TALOS_RT_DB_MAKE_HANDLE, 0, 3,
                TALOS_RT_DESCRIPTOR_EVENT, 0, 0, 0, eventHandle);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 1);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_TERMINATE);

  put32(bytes, operandOffset + 4, 0);
  put32(bytes, operandOffset + 8 + 4, 1);
  put32(bytes, operandOffset + 16 + 4, 2);
  put32(bytes, operandOffset + 24 + 4, 3);
  put64(bytes, constantOffset, UINT64_C(0xa5));
  put64(bytes, constantOffset + 8, UINT64_C(0x04));
  put64(bytes, constantOffset + 16, 5);
  put32(bytes, constantOffset + 24, TALOS_RT_DESCRIPTOR_EVENT);
  put64(bytes, constantOffset + 32, UINT64_MAX);
  put64(bytes, constantOffset + 40, UINT64_MAX);
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);

  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_NBA);
  put32(bytes, intrinsicOffset + 4, 3);
  put32(bytes, intrinsicOffset + 16, TALOS_RT_INTRINSIC_V1_EVENT_TRIGGER);
  put32(bytes, intrinsicOffset + 16 + 4, 1);
  put32(bytes, intrinsicOffset + 16 + 12, 1);
  put32(bytes, siteOffset, 0);
  put32(bytes, siteOffset + 4, 0);
  put32(bytes, siteOffset + 8, 3);
  put32(bytes, siteOffset + 16, 1);
  put32(bytes, siteOffset + 16 + 4, 3);
  put32(bytes, siteOffset + 16 + 8, 1);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeDriverBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
  std::vector<uint8_t> bytes = makeSchedulerBytecode();
  size_t stateOffset = bytes.size();
  bytes.resize(stateOffset + 2 * 32, 0);
  // Reinterpret the first handle as a 65-bit driver at state offset 65 and
  // replace the queued NBA with an immediate driver update.
  put32(bytes, codeOffset + 1 * 32 + 8, TALOS_RT_DESCRIPTOR_DRIVER);
  put32(bytes, codeOffset + 1 * 32 + 12, 65);
  put64(bytes, codeOffset + 1 * 32 + 24, 65);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_STORE_STATE, 0, 0, 1, 0);

  // Net [0,65), then its four-state driver [65,130).
  put32(bytes, stateOffset, UINT32_MAX - 1);
  put32(bytes, stateOffset + 4, 1);
  put64(bytes, stateOffset + 8, 0);
  put64(bytes, stateOffset + 16, UINT64_MAX);
  put64(bytes, stateOffset + 24, 65);
  put32(bytes, stateOffset + 32, UINT32_MAX);
  put32(bytes, stateOffset + 32 + 4, 1);
  put64(bytes, stateOffset + 32 + 8, 65);
  put64(bytes, stateOffset + 32 + 16, 0);
  put64(bytes, stateOffset + 32 + 24, 65);
  put64(bytes, 24, bytes.size());
  put64(bytes, 176, 2);
  put64(bytes, 184, bytes.size());
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

uint32_t driverFlags(uint8_t strength0, uint8_t strength1) {
  return 1u | ((static_cast<uint32_t>(strength0) + 1) << 3) |
         ((static_cast<uint32_t>(strength1) + 1) << 7);
}

uint32_t resolutionFlags(uint8_t resolution, bool driver) {
  return ((resolution & 3u) << 1) | ((resolution & 12u) << (driver ? 10 : 3));
}

std::vector<uint8_t> makeStrengthDriverBytecode(uint8_t resolution = 0) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
  std::vector<uint8_t> bytes = makeDriverBytecode();
  size_t stateOffset = get64(bytes, 168);
  size_t constantOffset = get64(bytes, 104);
  size_t secondDriver = bytes.size();
  size_t thirdDriver = secondDriver + 32;
  bytes.resize(thirdDriver + 32, 0);

  // Drivers zero and one are the polarity banks of a conditional gate. Their
  // x values encode strong L and strong H respectively. Driver two is an
  // ordinary strong driver used to test how those ranges combine.
  put32(bytes, stateOffset + 4, 1u | resolutionFlags(resolution, false));
  put32(bytes, stateOffset + 32 + 4,
        driverFlags(6, 0) | resolutionFlags(resolution, true));
  put32(bytes, secondDriver, UINT32_MAX);
  put32(bytes, secondDriver + 4,
        driverFlags(0, 6) | (uint32_t{1} << 11) |
            resolutionFlags(resolution, true));
  put64(bytes, secondDriver + 8, 130);
  put64(bytes, secondDriver + 16, 0);
  put64(bytes, secondDriver + 24, 65);
  put32(bytes, thirdDriver, UINT32_MAX);
  put32(bytes, thirdDriver + 4,
        driverFlags(6, 6) | resolutionFlags(resolution, true));
  put64(bytes, thirdDriver + 8, 195);
  put64(bytes, thirdDriver + 16, 0);
  put64(bytes, thirdDriver + 24, 65);

  // Exercise an atomic transition from a preloaded 0 to 1: release the low
  // bank without resolving, then drive the high bank and resolve once. The
  // branch also proves that a deferred changed-store reports no logical net
  // transition. Both handles are scalar views even though the descriptors are
  // wide.
  put32(bytes, shapeAt(bytes, 2) + 4, 1);
  put32(bytes, codeOffset + 1 * 32 + 12, 1);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_STORE_STATE,
              TALOS_RT_DB_STORE_STATE_CHANGED |
                  TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION,
              2, 1, 0);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_MAKE_HANDLE, 0, 3,
              TALOS_RT_DESCRIPTOR_DRIVER, 1, 0, 0, 130);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_BRANCH, 0, 2, 0, 0, 0, 0, 6);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_STORE_STATE, 0, 0, 3, 0);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_TERMINATE);
  put64(bytes, constantOffset, 1);
  put64(bytes, constantOffset + 8, 0);
  put64(bytes, 24, bytes.size());
  put64(bytes, 176, 4);
  put64(bytes, 184, bytes.size());
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeConnectedDriverBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
  std::vector<uint8_t> bytes = makeSchedulerBytecode();
  size_t stateOffset = bytes.size();
  size_t connectivityOffset = stateOffset + 3 * 32;
  bytes.resize(connectivityOffset + 32, 0);

  // The process drives net one. Net zero is a distinct logical descriptor in
  // the same scalar connectivity components.
  put32(bytes, codeOffset + 1 * 32 + 8, TALOS_RT_DESCRIPTOR_DRIVER);
  put32(bytes, codeOffset + 1 * 32 + 12, 130);
  put64(bytes, codeOffset + 1 * 32 + 24, 130);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_STORE_STATE, 0, 0, 1, 0);

  auto state = [&](size_t index, uint32_t kind, uint32_t flags,
                   uint64_t valueOffset, uint64_t targetOffset) {
    size_t record = stateOffset + index * 32;
    put32(bytes, record, kind);
    put32(bytes, record + 4, flags);
    put64(bytes, record + 8, valueOffset);
    put64(bytes, record + 16, targetOffset);
    put64(bytes, record + 24, 65);
  };
  state(0, UINT32_MAX - 1, 1, 0, UINT64_MAX);
  state(1, UINT32_MAX - 1, 1, 65, UINT64_MAX);
  state(2, UINT32_MAX, 1, 130, 65);

  put64(bytes, connectivityOffset, 0);
  put64(bytes, connectivityOffset + 8, 65);
  put64(bytes, connectivityOffset + 16, 65);
  put64(bytes, 24, bytes.size());
  put64(bytes, 176, 3);
  put64(bytes, 184, connectivityOffset);
  put64(bytes, 192, 1);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeMixedUWireDriverBytecode(bool overlap) {
  std::vector<uint8_t> bytes = makeConnectedDriverBytecode();
  size_t stateOffset = get64(bytes, 168);
  size_t connectivityOffset = get64(bytes, 184);
  bytes.insert(bytes.begin() + connectivityOffset, 32, 0);

  // Net zero is uwire and net one is wire. Both drivers target the wire side
  // of the aliases, so component-wide effective uwire semantics must still
  // reject overlap. The second driver otherwise targets distinct component 1.
  put32(bytes, stateOffset + 4, 5);
  put32(bytes, stateOffset + 32 + 4, 1);
  put32(bytes, stateOffset + 64 + 4, 1);
  put64(bytes, stateOffset + 64 + 24, 1);
  put32(bytes, connectivityOffset, UINT32_MAX);
  put32(bytes, connectivityOffset + 4, 1);
  put64(bytes, connectivityOffset + 8, 131);
  put64(bytes, connectivityOffset + 16, overlap ? 65 : 66);
  put64(bytes, connectivityOffset + 24, 1);

  size_t movedConnectivity = connectivityOffset + 32;
  bytes[movedConnectivity + 24] = 2;
  bytes[movedConnectivity + 25] = 0;
  bytes[movedConnectivity + 26] = 2;
  put64(bytes, 24, bytes.size());
  put64(bytes, 176, 4);
  put64(bytes, 184, movedConnectivity);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeMixedWiredDriverBytecode(bool rhsDominates) {
  std::vector<uint8_t> bytes = makeConnectedDriverBytecode();
  size_t stateOffset = get64(bytes, 168);
  size_t connectivityOffset = get64(bytes, 184);
  bytes.insert(bytes.begin() + connectivityOffset, 32, 0);

  // Net zero is wand, net one is wor, and each side contributes one strong
  // driver. The preserved port-dominance bit selects the simulated net kind.
  put32(bytes, stateOffset + 4, 1u | resolutionFlags(3, false));
  put32(bytes, stateOffset + 32 + 4, 1u | resolutionFlags(4, false));
  put32(bytes, stateOffset + 64 + 4,
        driverFlags(6, 6) | resolutionFlags(4, true));
  put32(bytes, connectivityOffset, UINT32_MAX);
  put32(bytes, connectivityOffset + 4,
        driverFlags(6, 6) | resolutionFlags(3, true));
  put64(bytes, connectivityOffset + 8, 195);
  put64(bytes, connectivityOffset + 16, 0);
  put64(bytes, connectivityOffset + 24, 65);

  size_t movedConnectivity = connectivityOffset + 32;
  bytes[movedConnectivity + 24] = 3;
  bytes[movedConnectivity + 25] = 4;
  bytes[movedConnectivity + 26] = rhsDominates ? 6 : 2;
  put64(bytes, 24, bytes.size());
  put64(bytes, 176, 4);
  put64(bytes, 184, movedConnectivity);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeMultiSinkWiredDriverBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
  std::vector<uint8_t> bytes = makeConnectedDriverBytecode();
  size_t stateOffset = get64(bytes, 168);
  size_t oldConnectivity = get64(bytes, 184);

  // Insert a second wand net before the driver. Net zero (wire) is dominated
  // independently by both wand endpoints, yielding two sinks of one kind.
  bytes.insert(bytes.begin() + stateOffset + 64, 32, 0);
  size_t connectivity = oldConnectivity + 32;
  bytes.resize(bytes.size() + 32, 0);
  put32(bytes, stateOffset + 32 + 4, 1u | resolutionFlags(3, false));
  put32(bytes, stateOffset + 64, UINT32_MAX - 1);
  put32(bytes, stateOffset + 64 + 4, 1u | resolutionFlags(3, false));
  put64(bytes, stateOffset + 64 + 8, 130);
  put64(bytes, stateOffset + 64 + 16, UINT64_MAX);
  put64(bytes, stateOffset + 64 + 24, 65);
  put32(bytes, stateOffset + 96 + 4,
        driverFlags(6, 6) | resolutionFlags(3, true));
  put64(bytes, stateOffset + 96 + 8, 195);
  put64(bytes, stateOffset + 96 + 16, 65);

  put32(bytes, codeOffset + 1 * 32 + 12, 195);
  put64(bytes, codeOffset + 1 * 32 + 24, 195);
  bytes.resize(connectivity + 130 * 32, 0);
  for (uint64_t bit = 0; bit != 65; ++bit) {
    for (uint64_t sink = 0; sink != 2; ++sink) {
      size_t record = connectivity + (bit * 2 + sink) * 32;
      put64(bytes, record, bit);
      put64(bytes, record + 8, (sink == 0 ? 65 : 130) + bit);
      put64(bytes, record + 16, 1);
      bytes[record + 24] = 0;
      bytes[record + 25] = 3;
      bytes[record + 26] = 6;
    }
  }
  put64(bytes, 24, bytes.size());
  put64(bytes, 176, 4);
  put64(bytes, 184, connectivity);
  put64(bytes, 192, 130);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeVPIBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(10);
  constexpr size_t operandOffset = codeOffset + 11 * 32;
  constexpr size_t constantOffset = operandOffset + 13 * 8;
  constexpr size_t continuationOffset = constantOffset + 32;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  constexpr size_t siteOffset = intrinsicOffset + 5 * 16;
  constexpr size_t stateOffset = siteOffset + 5 * 16;
  std::vector<uint8_t> bytes(stateOffset, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 10);
  putShapeTable(bytes, layoutOffset, 10);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 11);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, 13);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 32);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  put64(bytes, 136, intrinsicOffset);
  put64(bytes, 144, 5);
  put64(bytes, 152, siteOffset);
  put64(bytes, 160, 5);
  put64(bytes, 168, stateOffset);
  put64(bytes, 176, 0);
  put64(bytes, 184, stateOffset);

  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 16, 0);
  put64(bytes, functionOffset + 24, 11);
  put64(bytes, functionOffset + 32, 0);
  put64(bytes, functionOffset + 40, 10);
  put64(bytes, functionOffset + 56, 176);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 72, 0);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88, 1);

  auto layout = [&](size_t index, uint8_t kind, uint32_t width, uint64_t offset,
                    uint64_t size) {
    putLayout(bytes, layoutOffset, 10, index, kind, width, offset, size);
  };
  layout(0, TALOS_RT_DBREG_BITS, 64, 0, 8);
  layout(1, TALOS_RT_DBREG_STATUS, 64, 8, 8);
  layout(2, TALOS_RT_DBREG_BITS, 64, 16, 8);
  layout(3, TALOS_RT_DBREG_STATUS, 64, 24, 8);
  layout(4, TALOS_RT_DBREG_LOGIC, 65, 32, 32);
  layout(5, TALOS_RT_DBREG_STATUS, 64, 64, 8);
  layout(6, TALOS_RT_DBREG_LOGIC, 65, 72, 32);
  layout(7, TALOS_RT_DBREG_STATUS, 64, 104, 8);
  layout(8, TALOS_RT_DBREG_HANDLE, 256, 112, 32);
  layout(9, TALOS_RT_DBREG_LOGIC, 65, 144, 32);

  instruction(bytes, codeOffset, 0, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 1);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 6, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 2);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 3);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 4);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_STORE_STATE, 0, 0, 8, 6);
  instruction(bytes, codeOffset, 7, TALOS_RT_DB_LOAD_STATE, 0, 9, 8);
  instruction(bytes, codeOffset, 8, TALOS_RT_DB_STORE_FRAME, 0, 0, 9);
  instruction(bytes, codeOffset, 9, TALOS_RT_DB_STORE_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 0, 8, 0, 0, 65, 32);
  // Keep the process live so the test can inspect its process-owned automatic
  // state. Destroying the instance below releases that owner reference.
  instruction(bytes, codeOffset, 10, TALOS_RT_DB_CONTINUE);

  // ROOT -> cursor, status.
  put32(bytes, operandOffset, 0);
  put32(bytes, operandOffset + 8, 1);
  // CHILD(cursor) -> cursor, status.
  put32(bytes, operandOffset + 2 * 8 + 4, 0);
  put32(bytes, operandOffset + 3 * 8, 2);
  put32(bytes, operandOffset + 4 * 8, 3);
  // WRITE(cursor, value) -> status.
  put32(bytes, operandOffset + 5 * 8 + 4, 2);
  put32(bytes, operandOffset + 6 * 8 + 4, 6);
  put32(bytes, operandOffset + 7 * 8, 7);
  // READ(cursor) -> value, status.
  put32(bytes, operandOffset + 8 * 8 + 4, 2);
  put32(bytes, operandOffset + 9 * 8, 4);
  put32(bytes, operandOffset + 10 * 8, 5);
  // STATE_ALLOC(value) -> handle.
  put32(bytes, operandOffset + 11 * 8 + 4, 6);
  put32(bytes, operandOffset + 12 * 8, 8);

  put64(bytes, constantOffset, UINT64_C(0x123456789abcdef0));
  put64(bytes, constantOffset + 8, 1);
  put64(bytes, constantOffset + 16, UINT64_C(0x30));
  put32(bytes, continuationOffset, 0);
  put32(bytes, continuationOffset + 4, 0);
  put64(bytes, continuationOffset + 8, 0);

  struct Intrinsic {
    uint32_t id, inputs, outputs;
  };
  std::array<Intrinsic, 5> intrinsics{{
      {TALOS_RT_INTRINSIC_V1_VPI_ROOT, 0, 2},
      {TALOS_RT_INTRINSIC_V1_VPI_CHILD, 1, 2},
      {TALOS_RT_INTRINSIC_V1_VPI_WRITE, 2, 1},
      {TALOS_RT_INTRINSIC_V1_VPI_READ, 1, 2},
      {TALOS_RT_INTRINSIC_V1_STATE_ALLOC, 1, 1},
  }};
  std::array<uint32_t, 5> firstOperands{{0, 2, 5, 8, 11}};
  for (size_t index = 0; index != intrinsics.size(); ++index) {
    size_t intrinsic = intrinsicOffset + index * 16;
    put32(bytes, intrinsic, intrinsics[index].id);
    put32(bytes, intrinsic + 4, intrinsics[index].inputs);
    put32(bytes, intrinsic + 8, intrinsics[index].outputs);
    size_t site = siteOffset + index * 16;
    put32(bytes, site, index);
    put32(bytes, site + 4, firstOperands[index]);
    put32(bytes, site + 8, intrinsics[index].inputs);
    put32(bytes, site + 12, intrinsics[index].outputs);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makePartialAutomaticBytecode(bool nba) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(10);
  constexpr size_t operandOffset = codeOffset + 11 * 32;
  constexpr size_t constantOffset = operandOffset + 13 * 8;
  constexpr size_t continuationOffset = constantOffset + 32;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  constexpr size_t siteOffset = intrinsicOffset + 5 * 16;
  std::vector<uint8_t> bytes = makeVPIBytecode();
  // The 65-bit initial/replacement value is also read as signed i64 -3 for a
  // partially overlapping view [-3, 62).
  put64(bytes, constantOffset, UINT64_MAX - 2);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_CONSTANT, 0, 2, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_HANDLE_OFFSET, 0, 8, 8, 2, 0,
              65, 0);
  if (!nba) {
    instruction(bytes, codeOffset, 7, TALOS_RT_DB_STORE_STATE, 0, 0, 8, 6);
    instruction(bytes, codeOffset, 8, TALOS_RT_DB_LOAD_STATE, 0, 9, 8);
    instruction(bytes, codeOffset, 9, TALOS_RT_DB_STORE_FRAME, 0, 0, 9);
  } else {
    instruction(bytes, codeOffset, 7, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0,
                3);
    instruction(bytes, codeOffset, 8, TALOS_RT_DB_NOP);
    instruction(bytes, codeOffset, 9, TALOS_RT_DB_STORE_FRAME,
                TALOS_RT_DESCRIPTOR_STORAGE, 0, 8, 0, 0, 65, 0);
    size_t intrinsic = intrinsicOffset + 3 * 16;
    put32(bytes, intrinsic, TALOS_RT_INTRINSIC_V1_NBA);
    put32(bytes, intrinsic + 4, 2);
    put32(bytes, intrinsic + 8, 0);
    put32(bytes, intrinsic + 12, 0);
    size_t site = siteOffset + 3 * 16;
    put32(bytes, site, 3);
    put32(bytes, site + 4, 8);
    put32(bytes, site + 8, 2);
    put32(bytes, site + 12, 0);
    put32(bytes, operandOffset + 8 * 8 + 4, 6);
    put32(bytes, operandOffset + 9 * 8 + 4, 8);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeAutomaticFrameLoadBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(10);
  std::vector<uint8_t> bytes = makeVPIBytecode();
  put64(bytes, functionOffset + 24, 4);
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 8, 0, 0, 0, 65, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_LOAD_STATE, 0, 9, 8);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_STORE_FRAME, 0, 0, 9);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_TERMINATE);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeStaticHandleRoundTripBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(10);
  std::vector<uint8_t> bytes = makeVPIBytecode();
  put64(bytes, functionOffset + 24, 8);
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 8, 0, 0, 0, 65, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_HANDLE_ID, 0, 2, 8);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_HANDLE_OFFSET, 0, 8, 8,
              UINT32_MAX, 0, 4, 3);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_LOAD_STATE, 0, 9, 8);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_STORE_STATE, 0, 0, 8, 9);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_STORE_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 0, 8, 0, 0, 65, 0);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_STORE_FRAME, 0, 0, 2, 0, 0, 8,
              8);
  instruction(bytes, codeOffset, 7, TALOS_RT_DB_TERMINATE);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeStaticNBABytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(10);
  constexpr size_t operandOffset = codeOffset + 11 * 32;
  constexpr size_t constantOffset = operandOffset + 13 * 8;
  constexpr size_t continuationOffset = constantOffset + 32;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  constexpr size_t siteOffset = intrinsicOffset + 5 * 16;
  std::vector<uint8_t> bytes = makeVPIBytecode();
  put64(bytes, functionOffset + 24, 4);
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 8, 0, 0, 0, 65, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_CONSTANT, 0, 6);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 3);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_TERMINATE);
  size_t intrinsic = intrinsicOffset + 3 * 16;
  put32(bytes, intrinsic, TALOS_RT_INTRINSIC_V1_NBA);
  put32(bytes, intrinsic + 4, 2);
  put32(bytes, intrinsic + 8, 0);
  put32(bytes, intrinsic + 12, 0);
  size_t site = siteOffset + 3 * 16;
  put32(bytes, site, 3);
  put32(bytes, site + 4, 8);
  put32(bytes, site + 8, 2);
  put32(bytes, site + 12, 0);
  put32(bytes, operandOffset + 8 * 8 + 4, 6);
  put32(bytes, operandOffset + 9 * 8 + 4, 8);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

// makeStaticNBABytecode through static NBA site 1, into a handle `width` bits
// wide: up to 64 bits takes the scalar capture, wider the byte capture.
std::vector<uint8_t> makeStaticSiteNBABytecode(uint32_t width) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(10);
  constexpr size_t operandOffset = codeOffset + 11 * 32;
  constexpr size_t intrinsicOffset = operandOffset + 13 * 8 + 32 + 24;
  constexpr size_t siteOffset = intrinsicOffset + 5 * 16;
  std::vector<uint8_t> bytes = makeStaticNBABytecode();
  put64(bytes, functionOffset + 24, 5);
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 8, 0, 0, 0, width, 0);
  // The high value word of the 65-bit constant is 1.
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0, 0, 8);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 3);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_TERMINATE);
  put32(bytes, intrinsicOffset + 3 * 16, TALOS_RT_INTRINSIC_V1_STATIC_NBA);
  put32(bytes, intrinsicOffset + 3 * 16 + 4, 3);
  put32(bytes, siteOffset + 3 * 16 + 8, 3);
  put32(bytes, operandOffset + 10 * 8, 0);
  put32(bytes, operandOffset + 10 * 8 + 4, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

// ARGUMENT_REF_LOAD or ARGUMENT_REF_STORE through the reference at process
// frame offset 0, of a four-state 65-bit value at frame offset 32 (value
// plane, then unknown plane). Register 8 holds the reference, registers 0-2
// the plane size, bit width and flags, and register 6 the value.
std::vector<uint8_t> makeArgumentRefBytecode(bool store) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(10);
  constexpr size_t operandOffset = codeOffset + 11 * 32;
  constexpr size_t constantOffset = operandOffset + 13 * 8;
  constexpr size_t intrinsicOffset = constantOffset + 32 + 24;
  constexpr size_t siteOffset = intrinsicOffset + 5 * 16;
  std::vector<uint8_t> bytes = makeVPIBytecode();
  put64(bytes, functionOffset + 24, 7);
  putLayout(bytes, layoutOffset, 10, 1, TALOS_RT_DBREG_BITS, 64, 8, 8);
  putLayout(bytes, layoutOffset, 10, 8, TALOS_RT_DBREG_ARGUMENT_REF, 192, 112,
            24);
  // Plane size, bit width, flags (four-state bits).
  put64(bytes, constantOffset, 16);
  put64(bytes, constantOffset + 8, 65);
  put64(bytes, constantOffset + 16, 1);
  put64(bytes, constantOffset + 24, 0);
  size_t pc = 0;
  instruction(bytes, codeOffset, pc++, TALOS_RT_DB_LOAD_FRAME, 0, 8, 0, 0, 0,
              24, 0);
  if (store)
    instruction(bytes, codeOffset, pc++, TALOS_RT_DB_LOAD_FRAME, 0, 6, 0, 0, 0,
                32, 32);
  for (uint32_t reg = 0; reg != 3; ++reg)
    instruction(bytes, codeOffset, pc++, TALOS_RT_DB_CONSTANT, 0, reg, 0, 0, 0,
                0, reg * 8);
  instruction(bytes, codeOffset, pc++, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0,
              3);
  if (!store)
    instruction(bytes, codeOffset, pc++, TALOS_RT_DB_STORE_FRAME, 0, 0, 6, 0, 0,
                32, 32);
  instruction(bytes, codeOffset, pc, TALOS_RT_DB_TERMINATE);
  size_t intrinsic = intrinsicOffset + 3 * 16;
  put32(bytes, intrinsic,
        store ? TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_STORE
              : TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_LOAD);
  put32(bytes, intrinsic + 4, store ? 5 : 4);
  put32(bytes, intrinsic + 8, store ? 0 : 1);
  size_t site = siteOffset + 3 * 16;
  put32(bytes, site + 4, 8);
  put32(bytes, site + 8, store ? 5 : 4);
  put32(bytes, site + 12, store ? 0 : 1);
  std::array<uint32_t, 5> registers =
      store ? std::array<uint32_t, 5>{8, 6, 0, 1, 2}
            : std::array<uint32_t, 5>{8, 0, 1, 2, 6};
  for (size_t index = 0; index != registers.size(); ++index) {
    bool output = !store && index == 4;
    put32(bytes, operandOffset + (8 + index) * 8,
          output ? registers[index] : 0);
    put32(bytes, operandOffset + (8 + index) * 8 + 4,
          output ? 0 : registers[index]);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeAutomaticSpawnBytecode(uint32_t childRank = 0) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 2 * 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(5);
  constexpr size_t operandOffset = codeOffset + 8 * 32;
  constexpr size_t constantOffset = operandOffset + 4 * 8;
  constexpr size_t continuationOffset = constantOffset + 32;
  constexpr size_t intrinsicOffset = continuationOffset + 2 * 24;
  constexpr size_t siteOffset = intrinsicOffset + 2 * 16;
  constexpr size_t stateOffset = siteOffset + 2 * 16;
  std::vector<uint8_t> bytes(stateOffset + 2 * 32, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 2);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 5);
  putShapeTable(bytes, layoutOffset, 5);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 8);
  put64(bytes, 88, operandOffset);
  put64(bytes, 96, 4);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 32);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 2);
  put64(bytes, 136, intrinsicOffset);
  put64(bytes, 144, 2);
  put64(bytes, 152, siteOffset);
  put64(bytes, 160, 2);
  put64(bytes, 168, stateOffset);
  put64(bytes, 176, 2);
  put64(bytes, 184, bytes.size());

  auto function = [&](size_t index, uint64_t id, uint32_t scheduleRank,
                      uint64_t firstInstruction, uint64_t instructionCount,
                      uint64_t firstLayout, uint64_t layoutCount,
                      uint64_t scratchSize, uint64_t firstContinuation) {
    size_t record = functionOffset + index * 96;
    put64(bytes, record, id);
    put64(bytes, record + 8, scheduleRank);
    put64(bytes, record + 16, firstInstruction);
    put64(bytes, record + 24, instructionCount);
    put64(bytes, record + 32, firstLayout);
    put64(bytes, record + 40, layoutCount);
    put32(bytes, record + 48, 1);
    put64(bytes, record + 56, scratchSize);
    put64(bytes, record + 64, 8);
    put64(bytes, record + 72, firstContinuation);
    put64(bytes, record + 80, 1);
    // One eight-byte canonical capture plus the process flag.
    put64(bytes, record + 88, 17);
  };
  function(0, 1, 0, 0, 3, 0, 2, 64, 0);
  function(1, 2, childRank, 3, 5, 2, 3, 96, 1);

  auto layout = [&](size_t index, uint8_t kind, uint32_t width, uint64_t offset,
                    uint64_t size) {
    putLayout(bytes, layoutOffset, 5, index, kind, width, offset, size);
  };
  layout(0, TALOS_RT_DBREG_HANDLE, 256, 0, 32);
  layout(1, TALOS_RT_DBREG_HANDLE, 256, 32, 32);
  layout(2, TALOS_RT_DBREG_HANDLE, 256, 0, 32);
  layout(3, TALOS_RT_DBREG_LOGIC, 65, 32, 32);
  layout(4, TALOS_RT_DBREG_HANDLE, 256, 64, 32);

  instruction(bytes, codeOffset, 0, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 0, 0, 0, 0, 65, 0);
  instruction(bytes, codeOffset, 1, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_TERMINATE);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 0, 0, 0, 0, 65, 0);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_CONSTANT, 0, 1);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_INTRINSIC, 0, 0, 0, 0, 0, 0, 1);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_STORE_STATE, 0, 0, 0, 1);
  instruction(bytes, codeOffset, 7, TALOS_RT_DB_TERMINATE);

  // SPAWN input and output, followed by STATE_ALLOC input and output.
  put32(bytes, operandOffset + 4, 0);
  put32(bytes, operandOffset + 8, 1);
  put32(bytes, operandOffset + 2 * 8 + 4, 1);
  put32(bytes, operandOffset + 3 * 8, 2);
  put64(bytes, constantOffset, UINT64_C(0x123456789abcdef0));
  put64(bytes, constantOffset + 8, 1);
  put64(bytes, constantOffset + 16, UINT64_C(0x30));
  put64(bytes, constantOffset + 24, 0);
  for (size_t index = 0; index != 2; ++index) {
    size_t continuation = continuationOffset + index * 24;
    put32(bytes, continuation, index);
    put32(bytes, continuation + 4, 0);
    put64(bytes, continuation + 8, index == 0 ? 0 : 3);
    put32(bytes, continuation + 16, index == 0 ? 0 : childRank);
  }
  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_SPAWN);
  put32(bytes, intrinsicOffset + 4, 1);
  put32(bytes, intrinsicOffset + 8, 1);
  put32(bytes, intrinsicOffset + 12, 1);
  put32(bytes, intrinsicOffset + 16, TALOS_RT_INTRINSIC_V1_STATE_ALLOC);
  put32(bytes, intrinsicOffset + 16 + 4, 1);
  put32(bytes, intrinsicOffset + 16 + 8, 1);
  put32(bytes, siteOffset, 0);
  put32(bytes, siteOffset + 4, 0);
  put32(bytes, siteOffset + 8, 1);
  put32(bytes, siteOffset + 12, 1);
  put32(bytes, siteOffset + 16, 1);
  put32(bytes, siteOffset + 16 + 4, 2);
  put32(bytes, siteOffset + 16 + 8, 1);
  put32(bytes, siteOffset + 16 + 12, 1);
  for (size_t index = 0; index != 2; ++index) {
    size_t capture = stateOffset + index * 32;
    put32(bytes, capture, index);
    put32(bytes, capture + 4, 0);
    put64(bytes, capture + 8, 0);
    put64(bytes, capture + 16, UINT64_MAX);
    put64(bytes, capture + 24, 8);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makePreponedEventSpawnBytecode() {
  std::vector<uint8_t> bytes = makeAutomaticSpawnBytecode();
  size_t codeOffset = get64(bytes, 72);
  // The root reconstructs the canonical event capture and passes it through a
  // bytecode spawn. The child reconstructs the same capture and terminates.
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_EVENT, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_EVENT, 0, 0, 0, 0, 0, 0);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_NOP);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_NOP);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_NOP);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeSignalWaitSpawnBytecode() {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 2 * 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(5);
  constexpr size_t operandOffset = codeOffset + 8 * 32;
  constexpr size_t constantOffset = operandOffset + 4 * 8;
  constexpr size_t continuationOffset = constantOffset + 32;
  constexpr size_t intrinsicOffset = continuationOffset + 2 * 24;
  constexpr size_t siteOffset = intrinsicOffset + 2 * 16;
  constexpr size_t stateOffset = siteOffset + 2 * 16;
  std::vector<uint8_t> bytes = makeAutomaticSpawnBytecode();

  // The child materializes the scratch offset of its wait record, suspends on
  // that record, and resumes at its terminating continuation.
  bytes.insert(bytes.begin() + intrinsicOffset, 48, 0);
  put64(bytes, 24, bytes.size());
  put64(bytes, 128, 4);
  put64(bytes, 136, intrinsicOffset + 48);
  put64(bytes, 152, siteOffset + 48);
  put64(bytes, 168, stateOffset + 48);
  put64(bytes, 184, bytes.size());
  put64(bytes, functionOffset + 96 + 80, 3);
  put64(bytes, functionOffset + 96 + 88, 129);
  bytes[shapeAt(bytes, 3)] = TALOS_RT_DBREG_LOGIC;
  put32(bytes, shapeAt(bytes, 3) + 4, 64);
  put64(bytes, shapeAt(bytes, 3) + 8, 16);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_CONSTANT, 0, 1);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_SUSPEND, TALOS_RT_SUSPEND_EDGE,
              0, 1, 0, 0, 0, 1);
  instruction(bytes, codeOffset, 5, TALOS_RT_DB_CONSTANT, 0, 1);
  instruction(bytes, codeOffset, 6, TALOS_RT_DB_SUSPEND, TALOS_RT_SUSPEND_EDGE,
              0, 1, 0, 0, 0, 2);
  instruction(bytes, codeOffset, 7, TALOS_RT_DB_TERMINATE);
  put64(bytes, constantOffset, 8);
  put64(bytes, constantOffset + 8, 0);
  put32(bytes, continuationOffset + 2 * 24, 1);
  put32(bytes, continuationOffset + 2 * 24 + 4, 1);
  put64(bytes, continuationOffset + 2 * 24 + 8, 5);
  put32(bytes, continuationOffset + 2 * 24 + 16, 0);
  put32(bytes, continuationOffset + 3 * 24, 1);
  put32(bytes, continuationOffset + 3 * 24 + 4, 2);
  put64(bytes, continuationOffset + 3 * 24 + 8, 7);
  put32(bytes, continuationOffset + 3 * 24 + 16, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

struct DesignEventOnlyComputedWait {
  talos_rt_computed_wait_record_v1 wait{};
  talos_rt_computed_observer_v1 observer{};
  talos_rt_computed_dependency_v1 dependency{};
  talos_rt_computed_clause_v1 clause{};
  uint64_t previousValue = 0;
  uint64_t previousUnknown = 0;
};

constexpr uint64_t designEventOnlyObserverID = 7;
constexpr uint64_t designEventOnlyDependencyID = 0x7d02;

std::vector<uint8_t> makeEventOnlyComputedWaitBytecode() {
  std::vector<uint8_t> bytes = makeObserverBytecode(TALOS_RT_DBREG_BITS);
  size_t functionOffset = get64(bytes, 40);
  size_t layoutOffset = get64(bytes, 56);
  size_t codeOffset = get64(bytes, 72);
  size_t operandOffset = get64(bytes, 88);
  size_t constantOffset = get64(bytes, 104);
  size_t continuationOffset = get64(bytes, 120);

  bytes.insert(bytes.begin() + layoutOffset, 96, 0);
  layoutOffset += 96;
  codeOffset += 96;
  operandOffset += 96;
  constantOffset += 96;
  continuationOffset += 96;
  // A third register: the layout area grows from two records and shapes to
  // three and is rewritten below.
  constexpr size_t layoutGrowth = layoutTableSize(3) - layoutTableSize(2);
  bytes.insert(bytes.begin() + codeOffset, layoutGrowth, 0);
  std::fill(bytes.begin() + layoutOffset,
            bytes.begin() + layoutOffset + layoutTableSize(3), 0);
  codeOffset += layoutGrowth;
  operandOffset += layoutGrowth;
  constantOffset += layoutGrowth;
  continuationOffset += layoutGrowth;
  bytes.insert(bytes.begin() + operandOffset, 3 * 32, 0);
  operandOffset += 3 * 32;
  constantOffset += 3 * 32;
  continuationOffset += 3 * 32;
  bytes.resize(bytes.size() + 2 * 24, 0);

  put64(bytes, 24, bytes.size());
  put64(bytes, 48, 2);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 3);
  putShapeTable(bytes, layoutOffset, 3);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 5);
  put64(bytes, 88, operandOffset);
  put64(bytes, 104, constantOffset);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 3);
  put64(bytes, 136, bytes.size());
  put64(bytes, 152, bytes.size());
  put64(bytes, 168, bytes.size());
  put64(bytes, 184, bytes.size());

  size_t processFunction = functionOffset + 96;
  put64(bytes, processFunction, 8);
  put64(bytes, processFunction + 8, 0);
  put64(bytes, processFunction + 16, 2);
  put64(bytes, processFunction + 24, 3);
  put64(bytes, processFunction + 32, 2);
  put64(bytes, processFunction + 40, 1);
  put64(bytes, processFunction + 56, 8);
  put64(bytes, processFunction + 64, 8);
  put64(bytes, processFunction + 72, 1);
  put64(bytes, processFunction + 80, 2);
  // Process-function flags encode the canonical-frame byte count in two-byte
  // units alongside the process bit.
  put64(bytes, processFunction + 88,
        sizeof(DesignEventOnlyComputedWait) * 2 + 1);

  // The observer's handle and result registers (its result is scalar for
  // this event-primary wait), then the process's register.
  putLayout(bytes, layoutOffset, 3, 0, TALOS_RT_DBREG_HANDLE, 256, 0, 32);
  putLayout(bytes, layoutOffset, 3, 1, TALOS_RT_DBREG_BITS, 1, 32, 8);
  putLayout(bytes, layoutOffset, 3, 2, TALOS_RT_DBREG_BITS, 64, 0, 8);

  instruction(bytes, codeOffset, 2, TALOS_RT_DB_CONSTANT, 0, 0);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_SUSPEND,
              TALOS_RT_SUSPEND_OBSERVER, 0, 0, 0, 0, 0, 1);
  instruction(bytes, codeOffset, 4, TALOS_RT_DB_TERMINATE);
  put32(bytes, continuationOffset + 24, 1);
  put32(bytes, continuationOffset + 24 + 4, 0);
  put64(bytes, continuationOffset + 24 + 8, 2);
  put32(bytes, continuationOffset + 48, 1);
  put32(bytes, continuationOffset + 48 + 4, 1);
  put64(bytes, continuationOffset + 48 + 8, 4);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeDatabase(bool writable = true,
                                  bool withSource = true) {
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t typeOffset = 336;
  constexpr uint64_t stringOffset = 416;
  constexpr uint64_t stringSize = 28;
  constexpr uint64_t indexOffset = 448;
  std::vector<uint8_t> bytes(indexOffset + 48, 0);
  std::memcpy(bytes.data(), "OBDSGN1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16,
        TALOS_RT_DESIGN_PROFILE_READ |
            (writable ? TALOS_RT_DESIGN_PROFILE_WRITE : 0));
  put32(bytes, 20, TALOS_RT_DESIGN_DATABASE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, scopeOffset);
  put64(bytes, 48, scopeOffset);
  put64(bytes, 56, 1);
  put64(bytes, 64, objectOffset);
  put64(bytes, 72, 1);
  put64(bytes, 80, typeOffset);
  put64(bytes, 88, 1);
  put64(bytes, 96, stringOffset);
  put64(bytes, 104, stringSize);
  put64(bytes, 112, indexOffset);
  put64(bytes, 120, 2);
  put64(bytes, 128, stringOffset);
  put64(bytes, 144, stringOffset);
  put64(bytes, 160, stringOffset);

  put32(bytes, scopeOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiModule));
  put32(bytes, scopeOffset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
  put64(bytes, scopeOffset + 8, 1);
  put64(bytes, scopeOffset + 24, objectOffset);
  put64(bytes, scopeOffset + 40, stringOffset);
  if (withSource) {
    put64(bytes, scopeOffset + 48, stringOffset + 20);
    put64(bytes, scopeOffset + 56, (uint64_t{3} << 32) | 1);
  }

  put32(bytes, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STORAGE, vpiReg));
  put32(bytes, objectOffset + 4,
        TALOS_RT_DESIGN_CAP_READ | (writable ? TALOS_RT_DESIGN_CAP_WRITE : 0));
  put64(bytes, objectOffset + 8, 7);
  put64(bytes, objectOffset + 16, scopeOffset);
  if (withSource)
    put64(bytes, objectOffset + 32, stringOffset + 20);
  put64(bytes, objectOffset + 40, stringOffset + 4);
  put64(bytes, objectOffset + 48, typeOffset);
  put64(bytes, objectOffset + 56, 65);
  put64(bytes, objectOffset + 64, 64);
  put64(bytes, objectOffset + 72, 0);
  put64(bytes, objectOffset + 80, 0);
  if (withSource)
    put64(bytes, objectOffset + 88, (uint64_t{7} << 32) | 5);

  put32(bytes, typeOffset, TALOS_RT_DESIGN_RECORD_TYPE);
  put32(bytes, typeOffset + 4,
        TALOS_RT_DESIGN_TYPE_SCALAR |
            ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED)
             << 8));
  put64(bytes, typeOffset + 8, 65);
  put64(bytes, typeOffset + 16, 64);
  put64(bytes, typeOffset + 72, stringOffset + 14);
  std::memcpy(bytes.data() + stringOffset, "top\0top.value\0logic\0test.sv\0",
              stringSize);

  struct Entry {
    uint64_t hash;
    uint64_t name;
    uint64_t record;
  };
  std::array<Entry, 2> index{{
      {nameHash("top"), stringOffset, scopeOffset},
      {nameHash("top.value"), stringOffset + 4, objectOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeCompactStaticObjectDatabase() {
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t stringOffset = 416;
  constexpr uint64_t indexOffset = 448;
  constexpr uint64_t directoryOffset = 520;
  constexpr uint64_t semanticTypeOffset =
      directoryOffset + kSemanticDirectorySize;
  constexpr uint64_t semanticEdgeOffset = semanticTypeOffset + 2 * 64;
  constexpr uint64_t semanticRootOffset = semanticEdgeOffset + 24;
  constexpr uint64_t staticObjectOffset = semanticRootOffset + 2 * 8;
  constexpr uint64_t relationOffset = staticObjectOffset + 2 * 32;
  std::vector<uint8_t> bytes = makeDatabase(false);
  bytes.resize(relationOffset + 16, 0);
  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, 120, 3);
  put64(bytes, 160, relationOffset);
  put64(bytes, 168, 1);

  put64(bytes, directoryOffset, semanticTypeOffset);
  put64(bytes, directoryOffset + 8, 2);
  put64(bytes, directoryOffset + 16, semanticEdgeOffset);
  put64(bytes, directoryOffset + 24, 1);
  put64(bytes, directoryOffset + 32, semanticRootOffset);
  put64(bytes, directoryOffset + 40, 2);
  put64(bytes, directoryOffset + 160, staticObjectOffset);
  put64(bytes, directoryOffset + 168, 2);

  put32(
      bytes, semanticTypeOffset,
      TALOS_RT_DESIGN_SEMANTIC_ENUM | TALOS_RT_DESIGN_SEMANTIC_SIGNED |
          (vpiEnumTypespec << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  put32(bytes, semanticTypeOffset + 4, 0);
  put32(bytes, semanticTypeOffset + 8, 1);
  put32(bytes, semanticTypeOffset + 12, UINT32_MAX);
  put32(bytes, semanticTypeOffset + 16, UINT32_MAX);
  put32(bytes, semanticTypeOffset + 20, 14);
  put32(bytes, semanticTypeOffset + 64,
        TALOS_RT_DESIGN_SEMANTIC_INT | TALOS_RT_DESIGN_SEMANTIC_SIGNED |
            (vpiIntTypespec << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  put32(bytes, semanticTypeOffset + 64 + 12, UINT32_MAX);
  put32(bytes, semanticTypeOffset + 64 + 16, UINT32_MAX);
  put32(bytes, semanticEdgeOffset, 1);
  put32(bytes, semanticEdgeOffset + 4, TALOS_RT_DESIGN_SEMANTIC_EDGE_ENUM_BASE);
  put32(bytes, semanticRootOffset, (uint32_t{3} << 30) | 0);
  put32(bytes, semanticRootOffset + 4, 0);
  put32(bytes, semanticRootOffset + 8, (uint32_t{3} << 30) | 1);
  put32(bytes, semanticRootOffset + 12, 1);

  // A named enum typespec and its anonymous integral base typespec share the
  // physical module scope but are connected only by the relation table.
  put64(bytes, staticObjectOffset, 0);
  put32(bytes, staticObjectOffset + 8, 0);
  put32(bytes, staticObjectOffset + 12, 20);
  put32(bytes, staticObjectOffset + 16, 14);
  put32(bytes, staticObjectOffset + 20, 11);
  put32(bytes, staticObjectOffset + 24, 3);
  put16(bytes, staticObjectOffset + 28, vpiEnumTypespec);

  put64(bytes, staticObjectOffset + 32, 11);
  put32(bytes, staticObjectOffset + 32 + 8, 0);
  put32(bytes, staticObjectOffset + 32 + 12, 20);
  put32(bytes, staticObjectOffset + 32 + 20, 12);
  put32(bytes, staticObjectOffset + 32 + 24, 4);
  put16(bytes, staticObjectOffset + 32 + 28, vpiIntTypespec);

  put32(bytes, relationOffset, 0);
  put32(bytes, relationOffset + 4, (uint32_t{3} << 30) | 1);
  put32(bytes, relationOffset + 8, 0);
  put16(bytes, relationOffset + 12, vpiBaseTypespec);
  put16(bytes, relationOffset + 14, designRelationSource(3, vpiEnumTypespec));

  struct Entry {
    uint64_t hash;
    uint64_t name;
    uint64_t record;
  };
  std::array<Entry, 3> index{{
      {nameHash("top"), stringOffset, scopeOffset},
      {nameHash("top.value"), stringOffset + 4, objectOffset},
      {nameHash("logic"), stringOffset + 14, staticObjectOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeFixedPropertyDatabase(bool protectObject = true) {
  std::vector<uint8_t> bytes = makeDatabase();
  constexpr uint64_t stringOffset = 416;
  const uint32_t directoryOffset = static_cast<uint32_t>(bytes.size());
  const uint64_t semanticRootOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t propertyOffset = semanticRootOffset + 4;
  const uint64_t propertyCount = protectObject ? 3 : 2;
  bytes.resize(propertyOffset + propertyCount * 16, 0);
  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 32, semanticRootOffset);
  put64(bytes, directoryOffset + 40, 0);
  put64(bytes, directoryOffset + 112, propertyOffset);
  put64(bytes, directoryOffset + 120, propertyCount);
  put32(bytes, semanticRootOffset, UINT32_MAX);
  auto property = [&](uint64_t index, uint32_t source, uint16_t selector,
                      uint16_t kind, uint64_t payload) {
    uint64_t offset = propertyOffset + index * 16;
    put32(bytes, offset, source);
    put16(bytes, offset + 4, selector);
    put16(bytes, offset + 6, kind);
    put64(bytes, offset + 8, payload);
  };
  // The definition site is deliberately distinct from the use site encoded
  // in the scope record.  "logic" is reused from the canonical string pool.
  property(0, 0, vpiDefFile, 3, stringOffset + 14);
  property(1, 0, vpiDefLineNo, 1, 29);
  if (protectObject)
    property(2, uint32_t{1} << 30, vpiIsProtected, 0, 1);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeScopeIdentityPropertyDatabase() {
  std::vector<uint8_t> bytes = makeFixedPropertyDatabase(false);
  constexpr uint64_t stringOffset = 416;
  const uint32_t directoryOffset = static_cast<uint32_t>(bytes[12]) |
                                   (static_cast<uint32_t>(bytes[13]) << 8) |
                                   (static_cast<uint32_t>(bytes[14]) << 16) |
                                   (static_cast<uint32_t>(bytes[15]) << 24);
  const uint64_t propertyOffset = get64(bytes, directoryOffset + 112);
  constexpr uint64_t propertyCount = 7;
  bytes.resize(propertyOffset + propertyCount * 16, 0);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 120, propertyCount);
  auto property = [&](uint64_t index, uint16_t selector, uint16_t kind,
                      uint64_t payload) {
    uint64_t offset = propertyOffset + index * 16;
    put32(bytes, offset, 0); // The only scope record.
    put16(bytes, offset + 4, selector);
    put16(bytes, offset + 6, kind);
    put64(bytes, offset + 8, payload);
  };
  property(0, vpiTopModule, 0, 1);
  property(1, vpiCellInstance, 0, 1);
  property(2, vpiDefName, 3, stringOffset);
  property(3, vpiDefFile, 3, stringOffset + 14);
  property(4, vpiDefLineNo, 1, 29);
  property(5, vpiAutomatic, 0, 1);
  property(6, vpiTop, 0, 1);
  // vpiUnit is deliberately absent: false Boolean values are sparse.
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeAutomaticNamedEventDatabase() {
  std::vector<uint8_t> bytes = makeFixedPropertyDatabase(false);
  constexpr uint64_t objectOffset = 240;
  put32(bytes, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STORAGE, vpiNamedEvent));

  const uint32_t directoryOffset = get32(bytes, 12);
  const uint64_t propertyOffset = get64(bytes, directoryOffset + 112);
  const uint64_t propertyCount = get64(bytes, directoryOffset + 120);
  bytes.resize(bytes.size() + 16, 0);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 120, propertyCount + 1);
  const uint64_t automaticOffset = propertyOffset + propertyCount * 16;
  put32(bytes, automaticOffset, uint32_t{1} << 30);
  put16(bytes, automaticOffset + 4, vpiAutomatic);
  put16(bytes, automaticOffset + 6, 0); // Boolean property.
  put64(bytes, automaticOffset + 8, 1);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeDefinitionPropertyDatabase() {
  std::vector<uint8_t> bytes = makeDatabase();
  const uint32_t directoryOffset = static_cast<uint32_t>(bytes.size());
  const uint64_t definitionOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t bindingOffset =
      definitionOffset + talos::reflection::DefinitionLayout.size;
  bytes.resize(bindingOffset + talos::reflection::DefinitionBindingLayout.size,
               0);
  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 176, definitionOffset);
  put64(bytes, directoryOffset + 184, 1);
  put64(bytes, directoryOffset + 192, bindingOffset);
  put64(bytes, directoryOffset + 200, 1);

  put16(bytes, definitionOffset, vpiModule);
  put32(bytes, definitionOffset + 4, 4);  // "top.value"
  put32(bytes, definitionOffset + 8, 20); // "test.sv"
  put32(bytes, definitionOffset + 12, 29);
  put32(bytes, bindingOffset, 0); // The only scope record.
  put32(bytes, bindingOffset + 4, 0);
  put32(bytes, bindingOffset + 8, UINT32_MAX); // No member specialization.
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeProtectedScopeDatabase() {
  std::vector<uint8_t> bytes = makeFixedPropertyDatabase(false);
  const uint32_t directoryOffset = static_cast<uint32_t>(bytes[12]) |
                                   (static_cast<uint32_t>(bytes[13]) << 8) |
                                   (static_cast<uint32_t>(bytes[14]) << 16) |
                                   (static_cast<uint32_t>(bytes[15]) << 24);
  const uint64_t propertyOffset = get64(bytes, directoryOffset + 112);
  const uint64_t propertyCount = get64(bytes, directoryOffset + 120);
  EXPECT_EQ(propertyCount, 2u);
  bytes.resize(bytes.size() + 16, 0);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 120, propertyCount + 1);
  put32(bytes, propertyOffset + propertyCount * 16, 0);
  put16(bytes, propertyOffset + propertyCount * 16 + 4, vpiIsProtected);
  put16(bytes, propertyOffset + propertyCount * 16 + 6, 0);
  put64(bytes, propertyOffset + propertyCount * 16 + 8, 1);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeManagedScalarDatabase(uint32_t exactType,
                                               bool protectedObject = false,
                                               bool fourState = false,
                                               uint32_t scopeVPIKind = 0) {
  std::vector<uint8_t> bytes =
      protectedObject ? makeFixedPropertyDatabase(true) : makeDatabase(true);
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t typeOffset = 336;
  if (scopeVPIKind != 0)
    put32(bytes, 176,
          designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, scopeVPIKind));
  put32(bytes, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STORAGE, exactType));
  put32(bytes, objectOffset + 4,
        TALOS_RT_DESIGN_CAP_READ | TALOS_RT_DESIGN_CAP_WRITE);
  put64(bytes, objectOffset + 56, 64);
  put64(bytes, objectOffset + 64, 63);
  put64(bytes, objectOffset + 72, 0);
  put64(bytes, objectOffset + 80, 0);
  put32(bytes, typeOffset + 4,
        TALOS_RT_DESIGN_TYPE_SCALAR |
            ((fourState ? TALOS_RT_DESIGN_TYPE_FOUR_STATE : 0) << 8));
  put64(bytes, typeOffset + 8, 64);
  put64(bytes, typeOffset + 16, 63);
  put64(bytes, typeOffset + 24, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeBuiltinClassVariableDatabase(uint32_t semanticKind) {
  std::vector<uint8_t> bytes = makeManagedScalarDatabase(vpiClassVar);
  const bool mailbox = semanticKind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX;
  const uint32_t directoryOffset = static_cast<uint32_t>(bytes.size());
  const uint64_t typeOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t edgeOffset = typeOffset + (mailbox ? 2 : 1) * 64;
  const uint64_t rootOffset = edgeOffset + (mailbox ? 24 : 0);
  bytes.resize(rootOffset + 8, 0);
  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset, typeOffset);
  put64(bytes, directoryOffset + 8, mailbox ? 2 : 1);
  put64(bytes, directoryOffset + 16, edgeOffset);
  put64(bytes, directoryOffset + 24, mailbox ? 1 : 0);
  put64(bytes, directoryOffset + 32, rootOffset);
  put64(bytes, directoryOffset + 40, 1);
  put32(bytes, typeOffset,
        semanticKind | (vpiClassTypespec
                        << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  put32(bytes, typeOffset + 12, UINT32_MAX);
  put32(bytes, typeOffset + 16, UINT32_MAX);
  if (mailbox) {
    put32(bytes, typeOffset + 8, 1);
    put32(
        bytes, typeOffset + 64,
        TALOS_RT_DESIGN_SEMANTIC_BIT | TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE |
            (vpiBitTypespec << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
    put32(bytes, typeOffset + 64 + 12, UINT32_MAX);
    put32(bytes, typeOffset + 64 + 16, UINT32_MAX);
    put64(bytes, typeOffset + 64 + 32, 31);
    put32(bytes, edgeOffset, 1);
    put32(bytes, edgeOffset + 4, TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT);
  }
  put32(bytes, rootOffset, uint32_t{1} << 30);
  put32(bytes, rootOffset + 4, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeSemanticTraversalDatabase(bool wildcardAssoc = false) {
  std::vector<uint8_t> bytes = makeDatabase(false, true);
  constexpr uint32_t typeCount = 11;
  constexpr uint32_t edgeCount = 10;
  const uint32_t directoryOffset = static_cast<uint32_t>(bytes.size());
  const uint64_t typeOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t edgeOffset = typeOffset + uint64_t{typeCount} * 64;
  const uint64_t rootOffset = edgeOffset + uint64_t{edgeCount} * 24;
  bytes.resize(rootOffset + 8, 0);

  // HeaderReserved points at the optional semantic extension directory.
  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset, typeOffset);
  put64(bytes, directoryOffset + 8, typeCount);
  put64(bytes, directoryOffset + 16, edgeOffset);
  put64(bytes, directoryOffset + 24, edgeCount);
  put64(bytes, directoryOffset + 32, rootOffset);
  put64(bytes, directoryOffset + 40, 1);

  auto type = [&](uint32_t index, uint32_t kind, uint32_t flags,
                  uint32_t firstEdge, uint32_t edges, int64_t left = 0,
                  int64_t right = 0, uint64_t bitWidth = 0,
                  uint32_t queueBound = 0) {
    const uint64_t offset = typeOffset + uint64_t{index} * 64;
    uint32_t publicKind = 0;
    switch (kind) {
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_QUEUE:
      publicKind = vpiArrayTypespec;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_STRING:
      publicKind = vpiStringTypespec;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
      publicKind = vpiPackedArrayTypespec;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
      publicKind = vpiLogicTypespec;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
      publicKind = vpiStructTypespec;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_ENUM:
      publicKind = vpiEnumTypespec;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_MAILBOX:
      publicKind = vpiClassTypespec;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_BIT:
      publicKind = vpiBitTypespec;
      break;
    default:
      break;
    }
    put32(bytes, offset,
          kind | flags |
              (publicKind << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
    put32(bytes, offset + 4, firstEdge);
    put32(bytes, offset + 8, edges);
    put32(bytes, offset + 12, UINT32_MAX);
    put32(bytes, offset + 16, UINT32_MAX);
    put32(bytes, offset + 28, queueBound);
    put64(bytes, offset + 32, static_cast<uint64_t>(left));
    put64(bytes, offset + 40, static_cast<uint64_t>(right));
    put64(bytes, offset + 48, bitWidth);
  };
  type(0, TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY,
       TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE, 0, 1, 3, 0);
  type(1, TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY, 0, 1, 1);
  type(2, TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY,
       wildcardAssoc ? TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX : 0, 2, 2);
  type(3,
       wildcardAssoc ? TALOS_RT_DESIGN_SEMANTIC_UNTYPED
                     : TALOS_RT_DESIGN_SEMANTIC_STRING,
       0, 4, 0);
  type(4, TALOS_RT_DESIGN_SEMANTIC_QUEUE, 0, 4, 1, 0, 0, 0, 9);
  type(5, TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY,
       TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE | TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE,
       5, 1, 7, 4);
  type(6, TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT,
       TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE, 6, 2, 0, 0, 2);
  type(7, TALOS_RT_DESIGN_SEMANTIC_LOGIC, TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE,
       8, 0);
  type(8, TALOS_RT_DESIGN_SEMANTIC_ENUM, 0, 8, 1);
  type(9, TALOS_RT_DESIGN_SEMANTIC_BIT, 0, 9, 0);
  type(10, TALOS_RT_DESIGN_SEMANTIC_MAILBOX, 0, 9, 1);

  auto edge = [&](uint32_t index, uint32_t child, uint32_t role,
                  uint32_t ordinal, uint32_t name = 0,
                  uint64_t packedOffset = 0, uint32_t flags = 0) {
    const uint64_t offset = edgeOffset + uint64_t{index} * 24;
    put32(bytes, offset, child);
    put32(bytes, offset + 4,
          role | ((role == TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER
                       ? (flags == 0
                              ? static_cast<uint32_t>(
                                    TALOS_RT_DESIGN_SEMANTIC_EDGE_NOT_RANDOM)
                              : flags)
                       : 0)
                  << 8));
    put32(bytes, offset + 8, ordinal);
    put32(bytes, offset + 12, name);
    put64(bytes, offset + 16, packedOffset);
  };
  edge(0, 1, TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT, 0);
  edge(1, 2, TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT, 0);
  edge(2, 3, TALOS_RT_DESIGN_SEMANTIC_EDGE_ASSOC_INDEX, 0);
  edge(3, 4, TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT, 1);
  edge(4, 5, TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT, 0);
  edge(5, 6, TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT, 0);
  // Relative string-table offsets 14 and 8 spell "logic" and "value".
  edge(6, 7, TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER, 0, 14, 1,
       TALOS_RT_DESIGN_SEMANTIC_EDGE_RANDOM);
  edge(7, 8, TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER, 1, 8, 0,
       TALOS_RT_DESIGN_SEMANTIC_EDGE_RANDOM_CYCLIC);
  edge(8, 9, TALOS_RT_DESIGN_SEMANTIC_EDGE_ENUM_BASE, 0);
  edge(9, 9, TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT, 0);
  put32(bytes, rootOffset, uint32_t{1} << 30);
  put32(bytes, rootOffset + 4, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeNamedSemanticTypespecDatabase() {
  std::vector<uint8_t> bytes = makeSemanticTraversalDatabase();
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t directoryOffset = 496;
  constexpr uint64_t semanticTypeOffset =
      directoryOffset + kSemanticDirectorySize;
  constexpr uint64_t semanticEdgeOffset = semanticTypeOffset + 11 * 64;
  constexpr uint64_t semanticRootOffset = semanticEdgeOffset + 10 * 24;
  put32(bytes, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT,
                         vpiStructTypespec));
  put32(bytes, objectOffset + 4, TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC);
  put64(bytes, objectOffset + 80, 0);
  // A primary named aggregate has no typedef alias. Its semantic name proves
  // that this declaration defines the type rather than aliasing a built-in.
  put32(bytes, semanticTypeOffset + 6 * 64 + 20, 14);
  put32(bytes, semanticRootOffset + 4, 6);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeBuiltinAliasTypespecDatabase() {
  std::vector<uint8_t> bytes = makeSemanticTraversalDatabase();
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t semanticRootOffset =
      496 + kSemanticDirectorySize + 11 * 64 + 10 * 24;
  put32(
      bytes, objectOffset,
      designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiLogicTypespec));
  put32(bytes, objectOffset + 4, TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC);
  put64(bytes, objectOffset + 80, 0);
  put32(bytes, semanticRootOffset + 4, 7);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeDirectIntegralVectorDatabase() {
  std::vector<uint8_t> bytes = makeSemanticTraversalDatabase();
  constexpr uint64_t semanticTypeOffset = 496 + kSemanticDirectorySize;
  constexpr uint64_t semanticRootOffset =
      496 + kSemanticDirectorySize + 11 * 64 + 10 * 24;
  constexpr uint64_t logic = semanticTypeOffset + 7 * 64;
  put32(
      bytes, logic,
      TALOS_RT_DESIGN_SEMANTIC_LOGIC | TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE |
          TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE |
          (vpiLogicTypespec << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  put64(bytes, logic + 32, static_cast<uint64_t>(-2));
  put64(bytes, logic + 40, 5);
  put32(bytes, semanticRootOffset + 4, 7);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeMailboxSemanticDatabase() {
  std::vector<uint8_t> bytes = makeSemanticTraversalDatabase();
  constexpr uint64_t semanticRootOffset =
      496 + kSemanticDirectorySize + 11 * 64 + 10 * 24;
  put32(bytes, semanticRootOffset + 4, 10);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeStaticSemanticEndpointDatabase(bool classIdentity) {
  std::vector<uint8_t> bytes = makeSemanticTraversalDatabase();
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t stringOffset = 416;
  constexpr uint64_t directoryOffset = 496;
  constexpr uint64_t semanticTypeOffset =
      directoryOffset + kSemanticDirectorySize;
  constexpr uint64_t semanticEdgeOffset = semanticTypeOffset + 11 * 64;
  constexpr uint64_t semanticRootOffset = semanticEdgeOffset + 10 * 24;
  const uint64_t semanticRootCount = classIdentity ? 1 : 2;
  const uint64_t staticObjectOffset =
      semanticRootOffset + semanticRootCount * 8;
  const uint64_t indexOffset = staticObjectOffset + 32;
  bytes.resize(indexOffset + 3 * 24, 0);

  put64(bytes, 24, bytes.size());
  put64(bytes, 112, indexOffset);
  put64(bytes, 120, 3);
  put64(bytes, directoryOffset + 40, semanticRootCount);
  put64(bytes, directoryOffset + 160, staticObjectOffset);
  put64(bytes, directoryOffset + 168, 1);

  const uint32_t sourceKind =
      classIdentity ? vpiClassTypespec : vpiEnumTypespec;
  put32(bytes, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, sourceKind));
  put32(bytes, objectOffset + 4, TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC);

  const uint64_t sourceSemantic =
      semanticTypeOffset + (classIdentity ? 10 : 8) * 64;
  put32(bytes, semanticRootOffset + 4, classIdentity ? 10 : 8);
  if (classIdentity) {
    put32(bytes, sourceSemantic,
          TALOS_RT_DESIGN_SEMANTIC_CLASS |
              (vpiClassTypespec
               << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
    put32(bytes, sourceSemantic + 4, 0);
    put32(bytes, sourceSemantic + 8, 0);
    put32(bytes, sourceSemantic + 12, UINT32_MAX);
    put32(bytes, sourceSemantic + 16, uint32_t{3} << 30);
    put32(bytes, sourceSemantic + 20, 14);
    put32(bytes, sourceSemantic + 28, 0);
  } else {
    put32(bytes, sourceSemantic + 12, uint32_t{3} << 30);
    const uint64_t targetSemantic = semanticTypeOffset + 10 * 64;
    put32(bytes, targetSemantic,
          TALOS_RT_DESIGN_SEMANTIC_ENUM |
              (vpiEnumTypespec
               << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
    put32(bytes, targetSemantic + 4, 9);
    put32(bytes, targetSemantic + 8, 1);
    put32(bytes, targetSemantic + 12, UINT32_MAX);
    put32(bytes, targetSemantic + 16, UINT32_MAX);
    put32(bytes, targetSemantic + 20, 14);
    put32(bytes, targetSemantic + 28, 0);
    put32(bytes, semanticEdgeOffset + 9 * 24 + 4,
          TALOS_RT_DESIGN_SEMANTIC_EDGE_ENUM_BASE);
    put32(bytes, semanticRootOffset + 8, uint32_t{3} << 30);
    put32(bytes, semanticRootOffset + 12, 10);
  }

  put64(bytes, staticObjectOffset, 99);
  put32(bytes, staticObjectOffset + 8, 0);
  put32(bytes, staticObjectOffset + 12, 20);
  put32(bytes, staticObjectOffset + 16, 14);
  put32(bytes, staticObjectOffset + 20, 13);
  put32(bytes, staticObjectOffset + 24, 2);
  put16(bytes, staticObjectOffset + 28,
        classIdentity ? vpiClassDefn : vpiEnumTypespec);

  struct Entry {
    uint64_t hash;
    uint64_t name;
    uint64_t record;
  };
  std::array<Entry, 3> index{{
      {nameHash("top"), stringOffset, scopeOffset},
      {nameHash("top.value"), stringOffset + 4, objectOffset},
      {nameHash("logic"), stringOffset + 14, staticObjectOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeAliasedClassSemanticDatabase() {
  std::vector<uint8_t> bytes = makeStaticSemanticEndpointDatabase(true);
  constexpr uint64_t directory = 496;
  constexpr uint64_t originalTypes = directory + kSemanticDirectorySize;
  constexpr uint64_t originalStatic = originalTypes + 11 * 64 + 10 * 24 + 8;
  const uint64_t types = bytes.size();
  const uint64_t objects = types + 12 * 64;
  const uint64_t roots = objects + 2 * 32;
  const uint64_t nameIndex = roots + 2 * 8;
  bytes.resize(nameIndex + 4 * 24, 0);
  std::memcpy(bytes.data() + types, bytes.data() + originalTypes, 11 * 64);
  // The use has a typedef alias; the alias itself owns the unaliased class
  // typespec. Both refer to the same source class definition.
  std::memcpy(bytes.data() + types + 11 * 64,
              bytes.data() + originalTypes + 10 * 64, 64);
  put32(bytes, types + 10 * 64 + 12, (uint32_t{3} << 30) | 1);
  std::memcpy(bytes.data() + objects, bytes.data() + originalStatic, 32);
  std::memcpy(bytes.data() + objects + 32, bytes.data() + originalStatic, 32);
  put64(bytes, objects + 32, 100);
  put32(bytes, objects + 32 + 16, 8); // typedef value
  put16(bytes, objects + 32 + 28, vpiClassTypespec);
  put32(bytes, roots, uint32_t{1} << 30);
  put32(bytes, roots + 4, 10);
  put32(bytes, roots + 8, (uint32_t{3} << 30) | 1);
  put32(bytes, roots + 12, 11);
  put64(bytes, directory, types);
  put64(bytes, directory + 8, 12);
  put64(bytes, directory + 32, roots);
  put64(bytes, directory + 40, 2);
  put64(bytes, directory + 160, objects);
  put64(bytes, directory + 168, 2);
  const uint64_t index = get64(bytes, 112);
  std::array<std::array<uint64_t, 3>, 4> names{};
  for (uint64_t entry = 0; entry != 3; ++entry) {
    names[entry] = {get64(bytes, index + entry * 24),
                    get64(bytes, index + entry * 24 + 8),
                    get64(bytes, index + entry * 24 + 16)};
    if (names[entry][2] == originalStatic)
      names[entry][2] = objects;
  }
  names[3] = {nameHash("value"), 416 + 8, objects + 32};
  std::sort(names.begin(), names.end());
  for (uint64_t entry = 0; entry != names.size(); ++entry)
    for (uint64_t field = 0; field != 3; ++field)
      put64(bytes, nameIndex + entry * 24 + field * 8, names[entry][field]);
  put64(bytes, 112, nameIndex);
  put64(bytes, 120, names.size());
  // Production serialization also carries the explicit typedef-use edge.
  // Querying a class variable must still return the specialization (37.32).
  const uint64_t relation = bytes.size();
  bytes.resize(relation + 16, 0);
  put64(bytes, 160, relation);
  put64(bytes, 168, 1);
  put32(bytes, relation, 0);
  put32(bytes, relation + 4, (uint32_t{3} << 30) | 1);
  put16(bytes, relation + 12, vpiTypespec);
  put16(bytes, relation + 14, designRelationSource(1, vpiClassVar, false));
  put64(bytes, 24, bytes.size());
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeRootStaticRelationDatabase() {
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t classOffset = 336;
  constexpr uint64_t nestedClassOffset = 432;
  constexpr uint64_t methodOffset = 528;
  constexpr uint64_t relationOffset = 624;
  constexpr uint64_t stringOffset = 736;
  constexpr uint64_t stringSize = 49;
  constexpr uint64_t indexOffset = 792;
  std::vector<uint8_t> bytes(indexOffset + 120, 0);
  std::memcpy(bytes.data(), "OBDSGN1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_PROFILE_READ);
  put32(bytes, 20, TALOS_RT_DESIGN_DATABASE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, scopeOffset);
  put64(bytes, 48, scopeOffset);
  put64(bytes, 56, 1);
  put64(bytes, 64, objectOffset);
  put64(bytes, 72, 4);
  put64(bytes, 80, relationOffset);
  put64(bytes, 96, stringOffset);
  put64(bytes, 104, stringSize);
  put64(bytes, 112, indexOffset);
  put64(bytes, 120, 5);
  put64(bytes, 128, relationOffset);
  put64(bytes, 144, relationOffset);
  put64(bytes, 160, relationOffset);
  put64(bytes, 168, 7);

  put32(bytes, scopeOffset, designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, 0));
  put32(bytes, scopeOffset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
  put64(bytes, scopeOffset + 8, 1);
  put64(bytes, scopeOffset + 24, objectOffset);
  put64(bytes, scopeOffset + 40, stringOffset);

  put32(bytes, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiPackage));
  put64(bytes, objectOffset + 8, 2);
  put64(bytes, objectOffset + 16, scopeOffset);
  put64(bytes, objectOffset + 24, classOffset);
  put64(bytes, objectOffset + 40, stringOffset + 6);

  put32(bytes, classOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiClassDefn));
  put64(bytes, classOffset + 8, 3);
  put64(bytes, classOffset + 16, scopeOffset);
  put64(bytes, classOffset + 24, nestedClassOffset);
  put64(bytes, classOffset + 40, stringOffset + 12);

  put32(bytes, nestedClassOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiClassDefn));
  put64(bytes, nestedClassOffset + 8, 4);
  put64(bytes, nestedClassOffset + 16, scopeOffset);
  put64(bytes, nestedClassOffset + 24, methodOffset);
  put64(bytes, nestedClassOffset + 40, stringOffset + 19);

  // A source-visible class method keeps its executable code-unit record, but
  // lexical containment is relation-backed just like a static class record.
  put32(bytes, methodOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_FUNCTION, vpiFunction));
  put32(bytes, methodOffset + 4, TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR);
  put64(bytes, methodOffset + 8, 5);
  put64(bytes, methodOffset + 16, scopeOffset);
  put64(bytes, methodOffset + 40, stringOffset + 34);

  put32(bytes, relationOffset, 0);
  put32(bytes, relationOffset + 4, uint32_t{1} << 30);
  put32(bytes, relationOffset + 8, 0);
  put16(bytes, relationOffset + 12, vpiInstance);
  put16(bytes, relationOffset + 14, designRelationSource(0, 0, true));

  // The static records' physical sibling chain only provides image
  // reachability. These paired relations encode their actual lexical graph.
  put32(bytes, relationOffset + 16, 0);
  put32(bytes, relationOffset + 16 + 4, (uint32_t{1} << 30) | uint32_t{1});
  put16(bytes, relationOffset + 16 + 12, vpiClassDefn);
  put16(bytes, relationOffset + 16 + 14,
        designRelationSource(1, vpiPackage, true));

  put32(bytes, relationOffset + 32, 1);
  put32(bytes, relationOffset + 32 + 4, uint32_t{1} << 30);
  put16(bytes, relationOffset + 32 + 12, vpiScope);
  put16(bytes, relationOffset + 32 + 14, designRelationSource(1, vpiClassDefn));

  put32(bytes, relationOffset + 48, 1);
  put32(bytes, relationOffset + 48 + 4, (uint32_t{1} << 30) | uint32_t{2});
  put16(bytes, relationOffset + 48 + 12, vpiInternalScope);
  put16(bytes, relationOffset + 48 + 14,
        designRelationSource(1, vpiClassDefn, true));

  put32(bytes, relationOffset + 64, 1);
  put32(bytes, relationOffset + 64 + 4, (uint32_t{1} << 30) | uint32_t{3});
  put32(bytes, relationOffset + 64 + 8, 1);
  put16(bytes, relationOffset + 64 + 12, vpiInternalScope);
  put16(bytes, relationOffset + 64 + 14,
        designRelationSource(1, vpiClassDefn, true));

  put32(bytes, relationOffset + 80, 2);
  put32(bytes, relationOffset + 80 + 4, (uint32_t{1} << 30) | uint32_t{1});
  put16(bytes, relationOffset + 80 + 12, vpiScope);
  put16(bytes, relationOffset + 80 + 14, designRelationSource(1, vpiClassDefn));

  put32(bytes, relationOffset + 96, 3);
  put32(bytes, relationOffset + 96 + 4, (uint32_t{1} << 30) | uint32_t{1});
  put16(bytes, relationOffset + 96 + 12, vpiScope);
  put16(bytes, relationOffset + 96 + 14, designRelationSource(1, vpiFunction));

  std::memcpy(bytes.data() + stringOffset,
              "$root\0pkg::\0pkg::C\0pkg::C::Nested\0pkg::C::method\0",
              stringSize);
  struct Entry {
    uint64_t hash, name, record;
  };
  std::array<Entry, 5> index{{
      {nameHash("$root"), stringOffset, scopeOffset},
      {nameHash("pkg::"), stringOffset + 6, objectOffset},
      {nameHash("pkg::C"), stringOffset + 12, classOffset},
      {nameHash("pkg::C::Nested"), stringOffset + 19, nestedClassOffset},
      {nameHash("pkg::C::method"), stringOffset + 34, methodOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makePackageDefinitionLocationDatabase() {
  std::vector<uint8_t> bytes = makeRootStaticRelationDatabase();
  const uint64_t directoryOffset = bytes.size();
  const uint64_t propertyOffset = directoryOffset + kSemanticDirectorySize;
  bytes.resize(propertyOffset + 2 * 16, 0);
  put32(bytes, 12, static_cast<uint32_t>(directoryOffset));
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 112, propertyOffset);
  put64(bytes, directoryOffset + 120, 2);

  const uint32_t packageSource = uint32_t{1} << 30; // Object table index 0.
  const uint64_t existingString = get64(bytes, 96); // "$root" in the pool.
  put32(bytes, propertyOffset, packageSource);
  put16(bytes, propertyOffset + 4, vpiDefFile);
  put16(bytes, propertyOffset + 6, 3); // String property.
  put64(bytes, propertyOffset + 8, existingString);
  put32(bytes, propertyOffset + 16, packageSource);
  put16(bytes, propertyOffset + 20, vpiDefLineNo);
  put16(bytes, propertyOffset + 22, 1); // Integer property.
  put64(bytes, propertyOffset + 24, 7);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeClassMethodRelationDatabase() {
  constexpr uint64_t rootOffset = 176;
  constexpr uint64_t moduleOffset = 240;
  constexpr uint64_t packageOffset = 304;
  constexpr uint64_t classOffset = 400;
  constexpr uint64_t methodOffset = 496;
  constexpr uint64_t relationOffset = 592;
  constexpr uint64_t stringOffset = 704;
  constexpr uint64_t stringSize = 38;
  constexpr uint64_t indexOffset = 744;
  std::vector<uint8_t> bytes(indexOffset + 120, 0);
  std::memcpy(bytes.data(), "OBDSGN1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_PROFILE_READ);
  put32(bytes, 20, TALOS_RT_DESIGN_DATABASE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, rootOffset);
  put64(bytes, 48, rootOffset);
  put64(bytes, 56, 2);
  put64(bytes, 64, packageOffset);
  put64(bytes, 72, 3);
  put64(bytes, 80, relationOffset);
  put64(bytes, 96, stringOffset);
  put64(bytes, 104, stringSize);
  put64(bytes, 112, indexOffset);
  put64(bytes, 120, 5);
  put64(bytes, 128, relationOffset);
  put64(bytes, 144, relationOffset);
  put64(bytes, 160, relationOffset);
  put64(bytes, 168, 7);

  put32(bytes, rootOffset, designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, 0));
  put32(bytes, rootOffset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
  put64(bytes, rootOffset + 8, 1);
  put64(bytes, rootOffset + 24, moduleOffset);
  put64(bytes, rootOffset + 40, stringOffset);

  put32(bytes, moduleOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiModule));
  put32(bytes, moduleOffset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
  put64(bytes, moduleOffset + 8, 2);
  put64(bytes, moduleOffset + 16, rootOffset);
  put64(bytes, moduleOffset + 24, packageOffset);
  put64(bytes, moduleOffset + 40, stringOffset + 6);

  put32(bytes, packageOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiPackage));
  put64(bytes, packageOffset + 8, 3);
  put64(bytes, packageOffset + 16, moduleOffset);
  put64(bytes, packageOffset + 24, classOffset);
  put64(bytes, packageOffset + 40, stringOffset + 10);

  put32(bytes, classOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiClassDefn));
  put64(bytes, classOffset + 8, 4);
  put64(bytes, classOffset + 16, moduleOffset);
  put64(bytes, classOffset + 24, methodOffset);
  put64(bytes, classOffset + 40, stringOffset + 16);

  put32(bytes, methodOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_FUNCTION, vpiFunction));
  put32(bytes, methodOffset + 4, TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR);
  put64(bytes, methodOffset + 8, 5);
  put64(bytes, methodOffset + 16, moduleOffset);
  put64(bytes, methodOffset + 40, stringOffset + 23);

  put32(bytes, relationOffset, 0);
  put32(bytes, relationOffset + 4, 1);
  put16(bytes, relationOffset + 12, vpiModule);
  put16(bytes, relationOffset + 14, designRelationSource(0, 0, true));

  put32(bytes, relationOffset + 16, 0);
  put32(bytes, relationOffset + 16 + 4, uint32_t{1} << 30);
  put16(bytes, relationOffset + 16 + 12, vpiInstance);
  put16(bytes, relationOffset + 16 + 14, designRelationSource(0, 0, true));

  put32(bytes, relationOffset + 32, 0);
  put32(bytes, relationOffset + 32 + 4, (uint32_t{1} << 30) | uint32_t{1});
  put16(bytes, relationOffset + 32 + 12, vpiClassDefn);
  put16(bytes, relationOffset + 32 + 14,
        designRelationSource(1, vpiPackage, true));

  put32(bytes, relationOffset + 48, 1);
  put32(bytes, relationOffset + 48 + 4, uint32_t{1} << 30);
  put16(bytes, relationOffset + 48 + 12, vpiScope);
  put16(bytes, relationOffset + 48 + 14, designRelationSource(1, vpiClassDefn));

  put32(bytes, relationOffset + 64, 1);
  put32(bytes, relationOffset + 64 + 4, (uint32_t{1} << 30) | uint32_t{2});
  put16(bytes, relationOffset + 64 + 12, vpiInternalScope);
  put16(bytes, relationOffset + 64 + 14,
        designRelationSource(1, vpiClassDefn, true));

  put32(bytes, relationOffset + 80, 1);
  put32(bytes, relationOffset + 80 + 4, (uint32_t{1} << 30) | uint32_t{2});
  put16(bytes, relationOffset + 80 + 12, vpiMethods);
  put16(bytes, relationOffset + 80 + 14,
        designRelationSource(1, vpiClassDefn, true));

  put32(bytes, relationOffset + 96, 2);
  put32(bytes, relationOffset + 96 + 4, (uint32_t{1} << 30) | uint32_t{1});
  put16(bytes, relationOffset + 96 + 12, vpiScope);
  put16(bytes, relationOffset + 96 + 14, designRelationSource(1, vpiFunction));

  std::memcpy(bytes.data() + stringOffset,
              "$root\0top\0pkg::\0pkg::C\0pkg::C::method\0", stringSize);
  struct Entry {
    uint64_t hash, name, record;
  };
  std::array<Entry, 5> index{{
      {nameHash("$root"), stringOffset, rootOffset},
      {nameHash("top"), stringOffset + 6, moduleOffset},
      {nameHash("pkg::"), stringOffset + 10, packageOffset},
      {nameHash("pkg::C"), stringOffset + 16, classOffset},
      {nameHash("pkg::C::method"), stringOffset + 23, methodOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeCodeUnitDatabase() {
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t processOffset = 240;
  constexpr uint64_t functionOffset = 336;
  constexpr uint64_t stringOffset = 432;
  constexpr uint64_t stringSize = 20;
  constexpr uint64_t indexOffset = 456;
  std::vector<uint8_t> bytes(indexOffset + 72, 0);
  std::memcpy(bytes.data(), "OBDSGN1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16, TALOS_RT_DESIGN_PROFILE_READ);
  put32(bytes, 20, TALOS_RT_DESIGN_DATABASE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, scopeOffset);
  put64(bytes, 48, scopeOffset);
  put64(bytes, 56, 1);
  put64(bytes, 64, processOffset);
  put64(bytes, 72, 2);
  put64(bytes, 80, stringOffset);
  put64(bytes, 88, 0);
  put64(bytes, 96, stringOffset);
  put64(bytes, 104, stringSize);
  put64(bytes, 112, indexOffset);
  put64(bytes, 120, 3);
  put64(bytes, 128, stringOffset);
  put64(bytes, 144, stringOffset);
  put64(bytes, 160, stringOffset);

  put32(bytes, scopeOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiModule));
  put32(bytes, scopeOffset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
  put64(bytes, scopeOffset + 8, 1);
  put64(bytes, scopeOffset + 24, processOffset);
  put64(bytes, scopeOffset + 40, stringOffset);

  put32(bytes, processOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_PROCESS, vpiInitial));
  put64(bytes, processOffset + 8, 71);
  put64(bytes, processOffset + 16, scopeOffset);
  put64(bytes, processOffset + 24, functionOffset);
  put64(bytes, processOffset + 40, stringOffset + 4);

  put32(bytes, functionOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_FUNCTION, vpiFunction));
  put64(bytes, functionOffset + 8, 72);
  put64(bytes, functionOffset + 16, scopeOffset);
  put64(bytes, functionOffset + 40, stringOffset + 13);

  std::memcpy(bytes.data() + stringOffset, "top\0top.proc\0top.fn\0",
              stringSize);
  struct Entry {
    uint64_t hash;
    uint64_t name;
    uint64_t record;
  };
  std::array<Entry, 3> index{{
      {nameHash("top"), stringOffset, scopeOffset},
      {nameHash("top.proc"), stringOffset + 4, processOffset},
      {nameHash("top.fn"), stringOffset + 13, functionOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeAlwaysTypeDatabase(uint32_t alwaysType,
                                            bool protectedObject = false) {
  std::vector<uint8_t> bytes = makeCodeUnitDatabase();
  constexpr uint64_t processOffset = 240;
  put32(bytes, processOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_PROCESS, vpiAlways));

  struct Property {
    uint16_t selector;
    uint16_t kind;
    uint64_t payload;
  };
  std::vector<Property> properties{{vpiAlwaysType, 1, alwaysType}};
  if (protectedObject)
    properties.push_back({vpiIsProtected, 0, 1});
  std::sort(properties.begin(), properties.end(),
            [](const Property &left, const Property &right) {
              return left.selector < right.selector;
            });

  const uint64_t directoryOffset = bytes.size();
  const uint64_t semanticRootOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t propertyOffset = semanticRootOffset + 8;
  bytes.resize(propertyOffset + properties.size() * 16, 0);
  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 32, semanticRootOffset);
  put64(bytes, directoryOffset + 40, 0);
  put64(bytes, directoryOffset + 112, propertyOffset);
  put64(bytes, directoryOffset + 120, properties.size());
  put32(bytes, semanticRootOffset, UINT32_MAX);
  put32(bytes, semanticRootOffset + 4, UINT32_MAX);
  for (size_t index = 0; index != properties.size(); ++index) {
    const Property &property = properties[index];
    const uint64_t offset = propertyOffset + index * 16;
    put32(bytes, offset, uint32_t{1} << 30); // The process object record.
    put16(bytes, offset + 4, property.selector);
    put16(bytes, offset + 6, property.kind);
    put64(bytes, offset + 8, property.payload);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeAutomaticCodeUnitDatabase(bool automaticTask,
                                                   bool automaticFunction) {
  std::vector<uint8_t> bytes = makeCodeUnitDatabase();
  constexpr uint64_t processOffset = 240;
  put32(bytes, processOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_PROCESS, vpiTask));

  struct Property {
    uint32_t source;
    uint16_t selector;
    uint16_t kind;
    uint64_t payload;
  };
  std::vector<Property> properties;
  if (automaticTask)
    properties.push_back({uint32_t{1} << 30, vpiAutomatic, 0, 1});
  if (automaticFunction)
    properties.push_back({(uint32_t{1} << 30) | 1, vpiAutomatic, 0, 1});

  const uint64_t directoryOffset = bytes.size();
  const uint64_t semanticRootOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t propertyOffset = semanticRootOffset + 8;
  bytes.resize(propertyOffset + properties.size() * 16, 0);
  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 32, semanticRootOffset);
  put64(bytes, directoryOffset + 40, 0);
  put64(bytes, directoryOffset + 112, propertyOffset);
  put64(bytes, directoryOffset + 120, properties.size());
  put32(bytes, semanticRootOffset, UINT32_MAX);
  put32(bytes, semanticRootOffset + 4, UINT32_MAX);
  for (size_t index = 0; index != properties.size(); ++index) {
    const Property &property = properties[index];
    const uint64_t offset = propertyOffset + index * 16;
    put32(bytes, offset, property.source);
    put16(bytes, offset + 4, property.selector);
    put16(bytes, offset + 6, property.kind);
    put64(bytes, offset + 8, property.payload);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeStatementDatabase() {
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t childScopeOffset = 240;
  constexpr uint64_t processOffset = 304;
  constexpr uint64_t statementOffset = 400;
  constexpr uint64_t siteOffset = 520;
  constexpr uint64_t relationOffset = 568;
  constexpr uint64_t stringOffset = 616;
  constexpr uint64_t stringSize = 42;
  constexpr uint64_t indexOffset = 664;
  std::vector<uint8_t> bytes(indexOffset + 72, 0);
  std::memcpy(bytes.data(), "OBDSGN1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_PROFILE_READ);
  put32(bytes, 20, TALOS_RT_DESIGN_DATABASE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, scopeOffset);
  put64(bytes, 48, scopeOffset);
  put64(bytes, 56, 2);
  put64(bytes, 64, processOffset);
  put64(bytes, 72, 1);
  put64(bytes, 80, statementOffset);
  put64(bytes, 88, 0);
  put64(bytes, 96, stringOffset);
  put64(bytes, 104, stringSize);
  put64(bytes, 112, indexOffset);
  put64(bytes, 120, 3);
  put64(bytes, 128, statementOffset);
  put64(bytes, 136, 3);
  put64(bytes, 144, siteOffset);
  put64(bytes, 152, 3);
  put64(bytes, 160, relationOffset);
  put64(bytes, 168, 3);

  put32(bytes, scopeOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiModule));
  put32(bytes, scopeOffset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
  put64(bytes, scopeOffset + 8, 1);
  put64(bytes, scopeOffset + 24, childScopeOffset);
  put64(bytes, scopeOffset + 40, stringOffset);

  put32(bytes, childScopeOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiModule));
  put32(bytes, childScopeOffset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
  put64(bytes, childScopeOffset + 8, 2);
  put64(bytes, childScopeOffset + 16, scopeOffset);
  put64(bytes, childScopeOffset + 24, processOffset);
  put64(bytes, childScopeOffset + 40, stringOffset + 4);

  put32(bytes, processOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_PROCESS, vpiInitial));
  put64(bytes, processOffset + 8, 10);
  put64(bytes, processOffset + 16, childScopeOffset);
  put64(bytes, processOffset + 40, stringOffset + 14);

  auto statement = [&](size_t index, uint64_t id, uint32_t parent,
                       uint16_t kind, uint16_t flags, uint32_t line,
                       uint32_t column, uint32_t name) {
    size_t offset = statementOffset + index * 40;
    put64(bytes, offset, id);
    put32(bytes, offset + 8, 0);
    put32(bytes, offset + 12, 1);
    put32(bytes, offset + 16, parent);
    put32(bytes, offset + 20, 29);
    put32(bytes, offset + 24, name);
    put32(bytes, offset + 28, line);
    put32(bytes, offset + 32, column);
    put16(bytes, offset + 36, kind);
    put16(bytes, offset + 38, flags);
  };
  statement(0, 100, UINT32_MAX, vpiNamedBegin, TALOS_RT_DESIGN_STATEMENT_SCOPE,
            8, 1, 37);
  statement(1, 200, 0, vpiFor, 0, 9, 3, 0);
  statement(2, 300, 1, vpiNullStmt, 0, 10, 5, 0);
  auto site = [&](size_t index, uint64_t id, uint32_t statement,
                  uint16_t phase) {
    size_t offset = siteOffset + index * 16;
    put64(bytes, offset, id);
    put32(bytes, offset + 8, statement);
    put16(bytes, offset + 12, phase);
  };
  site(0, 1000, 0, 0);
  site(1, 1100, 1, 1);
  site(2, 1200, 1, 2);

  auto relation = [&](size_t index, uint32_t source, uint32_t target,
                      uint32_t ordinal, uint16_t selector,
                      uint16_t sourceKindAndTable) {
    size_t offset = relationOffset + index * 16;
    put32(bytes, offset, source);
    put32(bytes, offset + 4, (uint32_t{2} << 30) | target);
    put32(bytes, offset + 8, ordinal);
    put16(bytes, offset + 12, selector);
    put16(bytes, offset + 14, sourceKindAndTable);
  };
  relation(0, 0, 0, 0, vpiStmt, designRelationSource(1, vpiInitial));
  relation(1, 0, 1, 0, vpiStmt, designRelationSource(2, vpiNamedBegin, true));
  relation(2, 1, 2, 0, vpiStmt, designRelationSource(2, vpiFor));

  std::memcpy(bytes.data() + stringOffset,
              "top\0top.child\0top.child.proc\0test.sv\0body\0", stringSize);
  struct Entry {
    uint64_t hash, name, record;
  };
  std::array<Entry, 3> index{{
      {nameHash("top"), stringOffset, scopeOffset},
      {nameHash("top.child"), stringOffset + 4, childScopeOffset},
      {nameHash("top.child.proc"), stringOffset + 14, processOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeNestedModuleRelationDatabase() {
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t childScopeOffset = 240;
  constexpr uint64_t leafScopeOffset = 304;
  constexpr uint64_t relationOffset = 368;
  constexpr uint64_t stringOffset = 400;
  constexpr uint64_t stringSize = 29;
  constexpr uint64_t indexOffset = 432;
  std::vector<uint8_t> bytes(indexOffset + 72, 0);
  std::memcpy(bytes.data(), "OBDSGN1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_PROFILE_READ);
  put32(bytes, 20, TALOS_RT_DESIGN_DATABASE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, scopeOffset);
  put64(bytes, 48, scopeOffset);
  put64(bytes, 56, 3);
  put64(bytes, 64, relationOffset);
  put64(bytes, 80, relationOffset);
  put64(bytes, 96, stringOffset);
  put64(bytes, 104, stringSize);
  put64(bytes, 112, indexOffset);
  put64(bytes, 120, 3);
  put64(bytes, 128, relationOffset);
  put64(bytes, 144, relationOffset);
  put64(bytes, 160, relationOffset);
  put64(bytes, 168, 2);

  auto scope = [&](uint64_t offset, uint64_t id, uint64_t parent,
                   uint64_t firstChild, uint64_t name) {
    put32(bytes, offset,
          designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiModule));
    put32(bytes, offset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
    put64(bytes, offset + 8, id);
    put64(bytes, offset + 16, parent);
    put64(bytes, offset + 24, firstChild);
    put64(bytes, offset + 40, name);
  };
  scope(scopeOffset, 1, 0, childScopeOffset, stringOffset);
  scope(childScopeOffset, 2, scopeOffset, leafScopeOffset, stringOffset + 4);
  scope(leafScopeOffset, 3, childScopeOffset, 0, stringOffset + 14);

  auto relation = [&](size_t index, bool iterate, uint32_t targetScope) {
    size_t offset = relationOffset + index * 16;
    put32(bytes, offset, 1);
    put32(bytes, offset + 4, targetScope);
    put32(bytes, offset + 8, 0);
    put16(bytes, offset + 12, vpiModule);
    put16(bytes, offset + 14, designRelationSource(0, vpiModule, iterate));
  };
  relation(0, false, 0);
  relation(1, true, 2);

  std::memcpy(bytes.data() + stringOffset, "top\0top.child\0top.child.leaf\0",
              stringSize);
  struct Entry {
    uint64_t hash, name, record;
  };
  std::array<Entry, 3> index{{
      {nameHash("top"), stringOffset, scopeOffset},
      {nameHash("top.child"), stringOffset + 4, childScopeOffset},
      {nameHash("top.child.leaf"), stringOffset + 14, leafScopeOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeAggregateDatabase() {
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t typeOffset = 336;
  constexpr uint64_t fieldTypeOffset = typeOffset + 80;
  constexpr uint64_t scalarTypeOffset = fieldTypeOffset + 80;
  constexpr uint64_t stringOffset = scalarTypeOffset + 80;
  constexpr uint64_t stringSize = 33;
  constexpr uint64_t indexOffset = 616;
  std::vector<uint8_t> bytes(indexOffset + 48, 0);
  std::memcpy(bytes.data(), "OBDSGN1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 12, 0);
  put32(bytes, 16,
        TALOS_RT_DESIGN_PROFILE_READ | TALOS_RT_DESIGN_PROFILE_WRITE);
  put32(bytes, 20, TALOS_RT_DESIGN_DATABASE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, scopeOffset);
  put64(bytes, 48, scopeOffset);
  put64(bytes, 56, 1);
  put64(bytes, 64, objectOffset);
  put64(bytes, 72, 1);
  put64(bytes, 80, typeOffset);
  put64(bytes, 88, 3);
  put64(bytes, 96, stringOffset);
  put64(bytes, 104, stringSize);
  put64(bytes, 112, indexOffset);
  put64(bytes, 120, 2);
  put64(bytes, 128, stringOffset);
  put64(bytes, 144, stringOffset);
  put64(bytes, 160, stringOffset);

  put32(bytes, scopeOffset, TALOS_RT_DESIGN_RECORD_SCOPE);
  put32(bytes, scopeOffset + 4, TALOS_RT_DESIGN_CAP_ITERATE);
  put64(bytes, scopeOffset + 8, 1);
  put64(bytes, scopeOffset + 24, objectOffset);
  put64(bytes, scopeOffset + 40, stringOffset);

  put32(bytes, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STORAGE, vpiReg));
  put32(bytes, objectOffset + 4,
        TALOS_RT_DESIGN_CAP_READ | TALOS_RT_DESIGN_CAP_WRITE);
  put64(bytes, objectOffset + 8, 7);
  put64(bytes, objectOffset + 16, scopeOffset);
  put64(bytes, objectOffset + 40, stringOffset + 4);
  put64(bytes, objectOffset + 48, typeOffset);
  put64(bytes, objectOffset + 56, 65);
  put64(bytes, objectOffset + 64, 0);
  put64(bytes, objectOffset + 72, 0);
  put64(bytes, objectOffset + 80, 0);

  put32(bytes, typeOffset, TALOS_RT_DESIGN_RECORD_TYPE);
  put32(bytes, typeOffset + 4,
        TALOS_RT_DESIGN_TYPE_STRUCT |
            ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED)
             << 8));
  put64(bytes, typeOffset + 8, 65);
  put64(bytes, typeOffset + 16, 64);
  put64(bytes, typeOffset + 40, fieldTypeOffset);
  put64(bytes, typeOffset + 48, 1);
  put64(bytes, typeOffset + 72, stringOffset + 14);

  put32(bytes, fieldTypeOffset, TALOS_RT_DESIGN_RECORD_TYPE);
  put32(bytes, fieldTypeOffset + 4,
        TALOS_RT_DESIGN_TYPE_FIELD | (TALOS_RT_DESIGN_TYPE_FOUR_STATE << 8));
  put64(bytes, fieldTypeOffset + 8, 65);
  put64(bytes, fieldTypeOffset + 16, 64);
  put64(bytes, fieldTypeOffset + 32, scalarTypeOffset);
  put64(bytes, fieldTypeOffset + 56, 0);
  put64(bytes, fieldTypeOffset + 64, 0);
  put64(bytes, fieldTypeOffset + 72, stringOffset + 21);

  put32(bytes, scalarTypeOffset, TALOS_RT_DESIGN_RECORD_TYPE);
  put32(bytes, scalarTypeOffset + 4,
        TALOS_RT_DESIGN_TYPE_SCALAR |
            ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED)
             << 8));
  put64(bytes, scalarTypeOffset + 8, 65);
  put64(bytes, scalarTypeOffset + 16, 64);
  put64(bytes, scalarTypeOffset + 72, stringOffset + 27);

  std::memcpy(bytes.data() + stringOffset,
              "top\0top.value\0record\0value\0logic\0", stringSize);
  struct Entry {
    uint64_t hash;
    uint64_t name;
    uint64_t record;
  };
  std::array<Entry, 2> index{{
      {nameHash("top"), stringOffset, scopeOffset},
      {nameHash("top.value"), stringOffset + 4, objectOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(bytes, indexOffset + entry * 24, index[entry].hash);
    put64(bytes, indexOffset + entry * 24 + 8, index[entry].name);
    put64(bytes, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

enum class VPIShapeType {
  BasicScalar,
  BasicVector,
  PackedArrayOneBit,
  UnpackedArrayOfScalar,
  UnpackedArrayOfVector,
  PackedStructOneBit,
  PackedUnionOneBit,
  UnpackedStruct,
  UnpackedUnion,
  ShortReal,
  Real,
};

std::vector<uint8_t> makeVPIShapeDatabase(VPIShapeType shape,
                                          uint32_t exactVpiType) {
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t rootTypeOffset = 336;
  constexpr uint64_t nestedTypeOffset = rootTypeOffset + 80;
  constexpr uint64_t leafTypeOffset = nestedTypeOffset + 80;
  constexpr uint64_t stringOffset = leafTypeOffset + 80;
  const uint32_t physicalKind =
      exactVpiType == vpiNet || exactVpiType == vpiNetBit ||
              exactVpiType == vpiNetArray || exactVpiType == vpiRealNet ||
              exactVpiType == vpiShortRealNet
          ? TALOS_RT_DESIGN_RECORD_NET
          : TALOS_RT_DESIGN_RECORD_STORAGE;
  if (shape == VPIShapeType::BasicScalar ||
      shape == VPIShapeType::BasicVector || shape == VPIShapeType::ShortReal ||
      shape == VPIShapeType::Real) {
    std::vector<uint8_t> bytes = makeDatabase();
    const uint64_t width = shape == VPIShapeType::BasicScalar   ? 1
                           : shape == VPIShapeType::BasicVector ? 8
                           : shape == VPIShapeType::ShortReal   ? 32
                                                                : 64;
    const uint32_t flags =
        shape == VPIShapeType::ShortReal || shape == VPIShapeType::Real
            ? 0
            : TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED;
    put32(bytes, objectOffset, designRecordKind(physicalKind, exactVpiType));
    put64(bytes, objectOffset + 56, width);
    put64(bytes, objectOffset + 64, width - 1);
    put32(bytes, rootTypeOffset + 4,
          TALOS_RT_DESIGN_TYPE_SCALAR | (flags << 8));
    put64(bytes, rootTypeOffset + 8, width);
    put64(bytes, rootTypeOffset + 16, width - 1);
    put64(bytes, 32, imageChecksum(bytes));
    return bytes;
  }

  std::vector<uint8_t> bytes = makeAggregateDatabase();
  put32(bytes, objectOffset, designRecordKind(physicalKind, exactVpiType));

  auto type = [&](uint64_t offset, uint32_t kind, uint32_t flags,
                  uint64_t width, uint64_t element, uint64_t firstChild,
                  uint64_t childCount, uint64_t ordinalOrTag,
                  uint64_t packedOffset, uint64_t name) {
    std::fill(bytes.begin() + offset, bytes.begin() + offset + 80, 0);
    put32(bytes, offset, TALOS_RT_DESIGN_RECORD_TYPE);
    put32(bytes, offset + 4, kind | (flags << 8));
    put64(bytes, offset + 8, width);
    put64(bytes, offset + 16, width - 1);
    put64(bytes, offset + 24, 0);
    put64(bytes, offset + 32, element);
    put64(bytes, offset + 40, firstChild);
    put64(bytes, offset + 48, childCount);
    put64(bytes, offset + 56, ordinalOrTag);
    put64(bytes, offset + 64, packedOffset);
    put64(bytes, offset + 72, name);
  };
  auto setObjectWidth = [&](uint64_t width) {
    put64(bytes, objectOffset + 56, width);
    put64(bytes, objectOffset + 64, width - 1);
    put64(bytes, objectOffset + 72, 0);
  };

  const uint32_t fourState = TALOS_RT_DESIGN_TYPE_FOUR_STATE;
  const uint32_t packed = TALOS_RT_DESIGN_TYPE_PACKED;
  switch (shape) {
  case VPIShapeType::BasicScalar:
  case VPIShapeType::BasicVector:
  case VPIShapeType::ShortReal:
  case VPIShapeType::Real:
    break;
  case VPIShapeType::PackedArrayOneBit:
    type(rootTypeOffset, TALOS_RT_DESIGN_TYPE_ARRAY, fourState | packed, 1,
         nestedTypeOffset, 0, 0, 0, 0, stringOffset + 14);
    type(nestedTypeOffset, TALOS_RT_DESIGN_TYPE_ARRAY, fourState | packed, 1,
         leafTypeOffset, 0, 0, 0, 0, stringOffset + 21);
    type(leafTypeOffset, TALOS_RT_DESIGN_TYPE_SCALAR, fourState | packed, 1, 0,
         0, 0, 0, 0, stringOffset + 27);
    put64(bytes, 88, 3);
    setObjectWidth(1);
    break;
  case VPIShapeType::UnpackedArrayOfScalar:
  case VPIShapeType::UnpackedArrayOfVector: {
    const uint64_t width = shape == VPIShapeType::UnpackedArrayOfScalar ? 1 : 8;
    type(rootTypeOffset, TALOS_RT_DESIGN_TYPE_ARRAY, fourState, width,
         nestedTypeOffset, 0, 0, 0, 0, stringOffset + 14);
    type(nestedTypeOffset, TALOS_RT_DESIGN_TYPE_ARRAY, fourState, width,
         leafTypeOffset, 0, 0, 0, 0, stringOffset + 21);
    put64(bytes, rootTypeOffset + 16, 0);
    put64(bytes, nestedTypeOffset + 16, 0);
    type(leafTypeOffset, TALOS_RT_DESIGN_TYPE_SCALAR, fourState | packed, width,
         0, 0, 0, 0, 0, stringOffset + 27);
    put64(bytes, 88, 3);
    setObjectWidth(width);
    break;
  }
  case VPIShapeType::PackedStructOneBit:
  case VPIShapeType::PackedUnionOneBit:
  case VPIShapeType::UnpackedStruct:
  case VPIShapeType::UnpackedUnion: {
    const bool isUnion = shape == VPIShapeType::PackedUnionOneBit ||
                         shape == VPIShapeType::UnpackedUnion;
    const bool isPacked = shape == VPIShapeType::PackedStructOneBit ||
                          shape == VPIShapeType::PackedUnionOneBit;
    type(rootTypeOffset,
         isUnion ? TALOS_RT_DESIGN_TYPE_UNION : TALOS_RT_DESIGN_TYPE_STRUCT,
         fourState | (isPacked ? packed : 0), 1, 0, nestedTypeOffset, 1, 0, 0,
         stringOffset + 14);
    type(nestedTypeOffset, TALOS_RT_DESIGN_TYPE_FIELD, fourState, 1,
         leafTypeOffset, 0, 0, 0, 0, stringOffset + 21);
    type(leafTypeOffset, TALOS_RT_DESIGN_TYPE_SCALAR, fourState | packed, 1, 0,
         0, 0, 0, 0, stringOffset + 27);
    put64(bytes, 88, 3);
    setObjectWidth(1);
    break;
  }
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t>
makeVPIIndexedDatabase(int64_t outerLeft = 0, int64_t outerRight = 1,
                       int64_t packedLeft = 7, int64_t packedRight = 4,
                       uint32_t exactType = vpiRegArray,
                       uint32_t recordKind = TALOS_RT_DESIGN_RECORD_STORAGE,
                       bool innerPacked = true, bool elementSigned = false,
                       bool outerPacked = false) {
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t outerTypeOffset = 336;
  constexpr uint64_t packedTypeOffset = outerTypeOffset + 80;
  constexpr uint64_t scalarTypeOffset = packedTypeOffset + 80;
  constexpr uint64_t stringOffset = scalarTypeOffset + 80;
  std::vector<uint8_t> bytes = makeAggregateDatabase();
  const uint32_t fourState = TALOS_RT_DESIGN_TYPE_FOUR_STATE;
  const uint32_t packed = TALOS_RT_DESIGN_TYPE_PACKED;
  const uint32_t signedFlag = TALOS_RT_DESIGN_TYPE_SIGNED;
  const uint64_t outerExtent = static_cast<uint64_t>(
      outerLeft >= outerRight ? outerLeft - outerRight + 1
                              : outerRight - outerLeft + 1);
  const uint64_t packedExtent = static_cast<uint64_t>(
      packedLeft >= packedRight ? packedLeft - packedRight + 1
                                : packedRight - packedLeft + 1);
  const uint64_t width = outerExtent * packedExtent;
  auto type = [&](uint64_t offset, uint32_t kind, uint32_t flags,
                  uint64_t width, int64_t left, int64_t right, uint64_t element,
                  uint64_t name) {
    std::fill(bytes.begin() + offset, bytes.begin() + offset + 80, 0);
    put32(bytes, offset, TALOS_RT_DESIGN_RECORD_TYPE);
    put32(bytes, offset + 4, kind | (flags << 8));
    put64(bytes, offset + 8, width);
    put64(bytes, offset + 16, static_cast<uint64_t>(left));
    put64(bytes, offset + 24, static_cast<uint64_t>(right));
    put64(bytes, offset + 32, element);
    put64(bytes, offset + 72, name);
  };

  put32(bytes, objectOffset, designRecordKind(recordKind, exactType));
  put64(bytes, objectOffset + 48, outerTypeOffset);
  put64(bytes, objectOffset + 56, width);
  put64(bytes, objectOffset + 64, static_cast<uint64_t>(outerLeft));
  put64(bytes, objectOffset + 72, static_cast<uint64_t>(outerRight));
  type(outerTypeOffset, TALOS_RT_DESIGN_TYPE_ARRAY,
       fourState | (outerPacked ? packed : 0), width, outerLeft, outerRight,
       packedTypeOffset, stringOffset + 14);
  type(packedTypeOffset, TALOS_RT_DESIGN_TYPE_ARRAY,
       fourState | (innerPacked ? packed : 0) |
           (elementSigned ? signedFlag : 0),
       packedExtent, packedLeft, packedRight, scalarTypeOffset,
       stringOffset + 21);
  type(scalarTypeOffset, TALOS_RT_DESIGN_TYPE_SCALAR,
       fourState | packed | (elementSigned ? signedFlag : 0), 1, 0, 0, 0,
       stringOffset + 27);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

struct ResolvedNetRunSpec {
  uint32_t netType;
  uint64_t firstBit;
  uint64_t bitCount;
};

struct NetDelayRunSpec {
  uint64_t firstBit;
  uint64_t bitCount;
  int64_t rise;
  int64_t fall;
  int64_t third;
};

std::vector<uint8_t> makeVPINetPropertyDatabase(
    std::optional<uint32_t> netType, bool scalared = false,
    bool vectored = false, bool implicit = false,
    bool declarationAssign = false, uint32_t chargeStrength = 0,
    bool protectedObject = false, uint32_t exactType = vpiNetArray,
    std::optional<uint32_t> strength0 = std::nullopt,
    std::optional<uint32_t> strength1 = std::nullopt,
    std::optional<std::vector<ResolvedNetRunSpec>> resolvedRuns = std::nullopt,
    std::optional<std::vector<NetDelayRunSpec>> delayRuns = std::nullopt) {
  std::vector<uint8_t> bytes =
      makeVPIIndexedDatabase(0, 1, 7, 4, exactType, TALOS_RT_DESIGN_RECORD_NET);
  struct Property {
    uint16_t selector;
    uint16_t kind;
    uint64_t payload;
  };
  std::vector<Property> properties;
  if (netType)
    properties.push_back({vpiNetType, 1, *netType});
  if (scalared) {
    properties.push_back({vpiExplicitScalared, 0, 1});
    properties.push_back({vpiExpanded, 0, 1});
  }
  if (vectored)
    properties.push_back({vpiExplicitVectored, 0, 1});
  if (implicit)
    properties.push_back({vpiImplicitDecl, 0, 1});
  properties.push_back({vpiChargeStrength, 1, chargeStrength});
  if (declarationAssign) {
    properties.push_back({vpiNetDeclAssign, 0, 1});
    properties.push_back({vpiStrength0, 1, strength0.value_or(vpiStrongDrive)});
    properties.push_back({vpiStrength1, 1, strength1.value_or(vpiStrongDrive)});
  }
  if (protectedObject)
    properties.push_back({vpiIsProtected, 0, 1});
  std::sort(properties.begin(), properties.end(),
            [](const Property &left, const Property &right) {
              return left.selector < right.selector;
            });

  const uint64_t directoryOffset = bytes.size();
  const uint64_t semanticRootOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t propertyOffset = semanticRootOffset + 4;
  std::vector<ResolvedNetRunSpec> runs = resolvedRuns.value_or(
      netType ? std::vector<ResolvedNetRunSpec>{{*netType, 0, 8}}
              : std::vector<ResolvedNetRunSpec>{});
  const uint64_t resolvedRunOffset = propertyOffset + properties.size() * 16;
  const std::vector<NetDelayRunSpec> delays =
      delayRuns.value_or(std::vector<NetDelayRunSpec>{});
  const uint64_t delayRunOffset = resolvedRunOffset + runs.size() * 24;
  bytes.resize(delayRunOffset + delays.size() * 48, 0);
  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset + 32, semanticRootOffset);
  put64(bytes, directoryOffset + 40, 0);
  put64(bytes, directoryOffset + 112, propertyOffset);
  put64(bytes, directoryOffset + 120, properties.size());
  put64(bytes, directoryOffset + 128, resolvedRunOffset);
  put64(bytes, directoryOffset + 136, runs.size());
  put64(bytes, directoryOffset + 144, delayRunOffset);
  put64(bytes, directoryOffset + 152, delays.size());
  put32(bytes, semanticRootOffset, UINT32_MAX);
  for (size_t index = 0; index != properties.size(); ++index) {
    const Property &property = properties[index];
    const uint64_t offset = propertyOffset + index * 16;
    put32(bytes, offset, uint32_t{1} << 30); // The only object record.
    put16(bytes, offset + 4, property.selector);
    put16(bytes, offset + 6, property.kind);
    put64(bytes, offset + 8, property.payload);
  }
  for (size_t index = 0; index != runs.size(); ++index) {
    const ResolvedNetRunSpec &run = runs[index];
    const uint64_t offset = resolvedRunOffset + index * 24;
    put32(bytes, offset, 0); // The only physical object record.
    put32(bytes, offset + 4, run.netType);
    put64(bytes, offset + 8, run.firstBit);
    put64(bytes, offset + 16, run.bitCount);
  }
  for (size_t index = 0; index != delays.size(); ++index) {
    const NetDelayRunSpec &run = delays[index];
    const uint64_t offset = delayRunOffset + index * 48;
    put32(bytes, offset, 0); // The only physical object record.
    put64(bytes, offset + 8, run.firstBit);
    put64(bytes, offset + 16, run.bitCount);
    put64(bytes, offset + 24, static_cast<uint64_t>(run.rise));
    put64(bytes, offset + 32, static_cast<uint64_t>(run.fall));
    put64(bytes, offset + 40, static_cast<uint64_t>(run.third));
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t>
makeVPITypedArrayDatabase(uint32_t publicElementTypespec,
                          uint32_t semanticElementKind, uint64_t elementWidth,
                          uint32_t semanticElementFlags = 0,
                          uint32_t rootType = vpiRegArray,
                          uint32_t recordKind = TALOS_RT_DESIGN_RECORD_STORAGE,
                          uint32_t elementCount = 3) {
  std::vector<uint8_t> bytes =
      makeVPIIndexedDatabase(0, static_cast<int64_t>(elementCount - 1),
                             static_cast<int64_t>(elementWidth - 1), 0,
                             rootType, recordKind, true, false);
  const uint32_t directoryOffset = static_cast<uint32_t>(bytes.size());
  const uint64_t typeOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t edgeOffset = typeOffset + 2 * 64;
  const uint64_t rootOffset = edgeOffset + 24;
  bytes.resize(rootOffset + 8, 0);

  put32(bytes, 12, directoryOffset);
  put64(bytes, 24, bytes.size());
  put64(bytes, directoryOffset, typeOffset);
  put64(bytes, directoryOffset + 8, 2);
  put64(bytes, directoryOffset + 16, edgeOffset);
  put64(bytes, directoryOffset + 24, 1);
  put64(bytes, directoryOffset + 32, rootOffset);
  put64(bytes, directoryOffset + 40, 1);

  put32(
      bytes, typeOffset,
      TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY |
          TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE |
          (semanticElementFlags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) |
          (vpiArrayTypespec << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  put32(bytes, typeOffset + 4, 0);
  put32(bytes, typeOffset + 8, 1);
  put32(bytes, typeOffset + 12, UINT32_MAX);
  put32(bytes, typeOffset + 16, UINT32_MAX);
  put64(bytes, typeOffset + 32, 0);
  put64(bytes, typeOffset + 40, elementCount - 1);

  const uint64_t elementOffset = typeOffset + 64;
  put32(bytes, elementOffset,
        semanticElementKind | semanticElementFlags |
            (publicElementTypespec
             << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  put32(bytes, elementOffset + 12, UINT32_MAX);
  put32(bytes, elementOffset + 16, UINT32_MAX);

  put32(bytes, edgeOffset, 1);
  put32(bytes, edgeOffset + 4, TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT);
  put32(bytes, rootOffset, uint32_t{1} << 30);
  put32(bytes, rootOffset + 4, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeVPIManagedStringArrayDatabase() {
  std::vector<uint8_t> bytes = makeVPITypedArrayDatabase(
      vpiStringTypespec, TALOS_RT_DESIGN_SEMANTIC_STRING, 64, 0, vpiRegArray,
      TALOS_RT_DESIGN_RECORD_STORAGE, 1);
  constexpr uint64_t outerTypeOffset = 336;
  constexpr uint64_t scalarTypeOffset = outerTypeOffset + 80;
  constexpr uint64_t unusedTypeOffset = scalarTypeOffset + 80;
  constexpr uint64_t stringOffset = unusedTypeOffset + 80;
  auto scalar = [&](uint64_t offset) {
    std::fill(bytes.begin() + offset, bytes.begin() + offset + 80, 0);
    put32(bytes, offset, TALOS_RT_DESIGN_RECORD_TYPE);
    put32(bytes, offset + 4, TALOS_RT_DESIGN_TYPE_SCALAR);
    put64(bytes, offset + 8, 64);
    put64(bytes, offset + 16, 63);
    put64(bytes, offset + 72, stringOffset + 27);
  };
  put32(bytes, outerTypeOffset + 4, TALOS_RT_DESIGN_TYPE_ARRAY);
  put64(bytes, outerTypeOffset + 8, 64);
  put64(bytes, outerTypeOffset + 16, 0);
  put64(bytes, outerTypeOffset + 24, 0);
  put64(bytes, outerTypeOffset + 32, scalarTypeOffset);
  scalar(scalarTypeOffset);
  std::fill(bytes.begin() + unusedTypeOffset,
            bytes.begin() + unusedTypeOffset + 80, 0);
  put64(bytes, 88, 2);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

std::vector<uint8_t> makeVPIPortDatabase() {
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t typeOffset = 336;
  std::vector<uint8_t> bytes = makeDatabase();
  put32(bytes, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_PORT, vpiPort));
  put32(bytes, objectOffset + 4,
        TALOS_RT_DESIGN_CAP_READ | TALOS_RT_DESIGN_CAP_PORT_INPUT);
  put64(bytes, objectOffset + 56, 8);
  put64(bytes, objectOffset + 64, 7);
  put64(bytes, objectOffset + 72, 0);
  put32(bytes, typeOffset + 4,
        TALOS_RT_DESIGN_TYPE_SCALAR |
            ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED)
             << 8));
  put64(bytes, typeOffset + 8, 8);
  put64(bytes, typeOffset + 16, 7);
  put64(bytes, typeOffset + 24, 0);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

struct Fixture {
  std::vector<uint8_t> bytecode = makeBytecode();
  std::vector<uint8_t> database = makeDatabase();
  talos_rt_execution_descriptor_v1 execution{};
  talos_rt_design_bytecode_entry_v1 entry{};
  std::array<uint32_t, 1> continuations{{0}};
  talos_rt_frame_layout_v1 layout{};
  talos_rt_process_descriptor_v1 descriptor{};

  Fixture() {
    execution = {TALOS_RT_VERSION,
                 TALOS_RT_EXECUTION_HAS_BYTECODE |
                     TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                     TALOS_RT_EXECUTION_VPI_READ | TALOS_RT_EXECUTION_VPI_WRITE,
                 0,
                 bytecode.data(),
                 bytecode.size(),
                 database.data(),
                 database.size(),
                 65,
                 imageChecksum(bytecode),
                 nullptr,
                 0,
                 0,
                 0,
                 nullptr,
                 0,
                 nullptr,
                 0};
    entry = {&execution, 0, 0};
    layout = {TALOS_RT_VERSION,
              0,
              32,
              8,
              nullptr,
              0,
              static_cast<uint32_t>(continuations.size()),
              continuations.data(),
              0};
    layout.checksum = frameChecksum(layout);
    descriptor = {{TALOS_RT_DESCRIPTOR_PROCESS, 0, 9},
                  TALOS_RT_VERSION,
                  0,
                  TALOS_RT_TIER_MASK_BYTECODE,
                  0,
                  &layout,
                  nullptr,
                  nullptr,
                  nullptr,
                  nullptr,
                  &execution,
                  &entry};
  }
};

// Two-tier B4: two process functions share one instruction range (as the
// encoder emits for equal instances) and name their suspension (or CONTINUE)
// continuation by ordinal 1; each function's own record gives the cross-tier
// id it suspends at (5 for the first, 9 for the second).
std::vector<uint8_t>
makeSharedSuspendBytecode(uint16_t opcode = TALOS_RT_DB_SUSPEND) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 2 * 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(1);
  constexpr size_t constantOffset = codeOffset + 3 * 32;
  constexpr size_t continuationOffset = constantOffset + 8;
  std::vector<uint8_t> bytes(continuationOffset + 4 * 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 2);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 1);
  putShapeTable(bytes, layoutOffset, 1);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 3);
  put64(bytes, 88, constantOffset);
  put64(bytes, 104, constantOffset);
  put64(bytes, 112, 8);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 4);
  for (size_t offset = 136; offset < 200; offset += 16)
    put64(bytes, offset, bytes.size());
  for (uint32_t function = 0; function != 2; ++function) {
    size_t record = functionOffset + function * 96;
    put64(bytes, record, function + 1);
    put64(bytes, record + 8, function);
    put64(bytes, record + 16, 0); // shared instruction range
    put64(bytes, record + 24, 3);
    put64(bytes, record + 32, 0); // shared layout range
    put64(bytes, record + 40, 1);
    put64(bytes, record + 56, 8);
    put64(bytes, record + 64, 8);
    put64(bytes, record + 72, function * 2);
    put64(bytes, record + 80, 2);
    put64(bytes, record + 88, 1);
    size_t entry = continuationOffset + function * 2 * 24;
    put32(bytes, entry, function);
    put32(bytes, entry + 24, function);
    put32(bytes, entry + 24 + 4, function ? 9 : 5);
    put64(bytes, entry + 24 + 8, 2);
  }
  putLayout(bytes, layoutOffset, 1, 0, TALOS_RT_DBREG_BITS, 64, 0, 8);
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_CONSTANT, 0, 0, 0, 0, 0, 0, 0);
  if (opcode == TALOS_RT_DB_SUSPEND)
    instruction(bytes, codeOffset, 1, TALOS_RT_DB_SUSPEND,
                TALOS_RT_SUSPEND_DELAY, 0, 0, 0, 0, 0, 1);
  else
    instruction(bytes, codeOffset, 1, opcode, 0, 0, 0, 0, 0, 0, 1);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_TERMINATE);
  put64(bytes, constantOffset, 3);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

// A process calls a virtual function with one four-state argument/result.
// Both functions share layouts; the retained method body returns its argument,
// whereas the native entry below changes it, proving which executor ran.
std::vector<uint8_t>
makeNativeMethodBytecode(bool interfaceCall, uint32_t width,
                         uint8_t kind = TALOS_RT_DBREG_LOGIC,
                         bool staticMethod = false) {
  constexpr size_t functions = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layouts = functions + 2 * 96;
  uint32_t layoutCount = staticMethod ? 7 : 4;
  size_t code = layouts + layoutTableSize(layoutCount);
  size_t operands = code + 7 * 32;
  size_t constants = operands + 6 * 8;
  size_t continuations = constants + 32 + 24 + 4 * 16;
  uint32_t stride =
      kind == TALOS_RT_DBREG_MANAGED_REF ? 8 : ((width + 63) / 64) * 8;
  uint32_t planes =
      kind == TALOS_RT_DBREG_LOGIC || kind == TALOS_RT_DBREG_MANAGED_REF ? 2
                                                                         : 1;
  std::vector<uint8_t> bytes(continuations + 2 * 24, 0);
  std::memcpy(bytes.data(), TALOS_RT_DESIGN_BYTECODE_MAGIC, 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functions);
  put64(bytes, 48, 2);
  put64(bytes, 56, layouts);
  put64(bytes, 64, layoutCount);
  putShapeTable(bytes, layouts, layoutCount);
  put64(bytes, 72, code);
  put64(bytes, 80, 7);
  put64(bytes, 88, operands);
  put64(bytes, 96, 6);
  put64(bytes, 104, constants);
  put64(bytes, 112, continuations - constants);
  put64(bytes, 120, continuations);
  put64(bytes, 128, 2);
  for (size_t offset = 136; offset < 200; offset += 16)
    put64(bytes, offset, bytes.size());
  for (uint32_t function = 0; function != 2; ++function) {
    size_t record = functions + function * 96;
    put64(bytes, record, function + 1);
    put64(bytes, record + 16, function ? 6 : 0);
    put64(bytes, record + 24, function ? 1 : 6);
    put64(bytes, record + 32, function && staticMethod ? 4 : 0);
    put64(bytes, record + 40, function && staticMethod ? 3 : 4);
    put32(bytes, record + 48, function ? (staticMethod ? 2 : 3) : 0);
    put32(bytes, record + 52, function ? 1 : 0);
    put64(bytes, record + 56, 40 + stride * 4);
    put64(bytes, record + 64, 8);
    put64(bytes, record + 72, function);
    put64(bytes, record + 80, 1);
    put64(bytes, record + 88,
          function ? 0
                   : TALOS_RT_DESIGN_FUNCTION_PROCESS |
                         (uint64_t{8 + stride * 4} << 1));
    put32(bytes, continuations + function * 24, function);
    put64(bytes, continuations + function * 24 + 8, function ? 6 : 0);
  }
  putLayout(bytes, layouts, layoutCount, 0, TALOS_RT_DBREG_HANDLE, 256, 0, 32);
  putLayout(bytes, layouts, layoutCount, 1, TALOS_RT_DBREG_MANAGED, 64, 32, 8,
            TALOS_RT_DBREG_CLASS_HANDLE);
  uint8_t flags =
      kind == TALOS_RT_DBREG_MANAGED ? TALOS_RT_DBREG_CLASS_HANDLE : 0;
  putLayout(bytes, layouts, layoutCount, 2, kind, width, 40, stride * planes,
            flags);
  putLayout(bytes, layouts, layoutCount, 3, kind, width, 40 + stride * 2,
            stride * planes, flags);
  if (staticMethod) {
    putLayout(bytes, layouts, layoutCount, 4, TALOS_RT_DBREG_HANDLE, 256, 0,
              32);
    putLayout(bytes, layouts, layoutCount, 5, kind, width, 32, stride * planes,
              flags);
    putLayout(bytes, layouts, layoutCount, 6, kind, width, 32 + stride * planes,
              stride * planes, flags);
  }
  uint32_t maps[][2] = {{0, 0}, {1, 1}, {2, 2}, {3, 3}, {3, 0}, {3, 2}};
  if (staticMethod) {
    maps[1][1] = 2;
    maps[3][1] = 2;
    maps[5][0] = 2;
    maps[5][1] = 1;
  }
  for (size_t index = 0; index != 6; ++index) {
    put32(bytes, operands + index * 8, maps[index][0]);
    put32(bytes, operands + index * 8 + 4, maps[index][1]);
  }
  instruction(bytes, code, 0, TALOS_RT_DB_CONSTANT);
  instruction(bytes, code, 1, TALOS_RT_DB_LOAD_FRAME, 0, 1);
  instruction(bytes, code, 2, TALOS_RT_DB_LOAD_FRAME, 0, 2, 0, 0, 0, 0, 8);
  instruction(bytes, code, 3,
              staticMethod    ? TALOS_RT_DB_NATIVE_DIRECT_CALL
              : interfaceCall ? TALOS_RT_DB_NATIVE_INTERFACE_CALL
                              : TALOS_RT_DB_NATIVE_VIRTUAL_CALL,
              1,
              staticMethod    ? 1
              : interfaceCall ? 4
                              : 0,
              staticMethod ? UINT32_MAX : 1, 0, staticMethod ? 2 : 3, 32,
              staticMethod ? 1 : 17);
  instruction(bytes, code, 4, TALOS_RT_DB_STORE_FRAME, 0, 0, 3, 0, 0, 0,
              8 + stride * 2);
  instruction(bytes, code, 5, TALOS_RT_DB_TERMINATE);
  instruction(bytes, code, 6, TALOS_RT_DB_RETURN, 0, 0, 5, 1);
  size_t site = constants + 32;
  put32(bytes, site, 3);
  put32(bytes, site + 4, planes);
  put32(bytes, site + 8, planes);
  uint32_t nativeSize =
      kind == TALOS_RT_DBREG_MANAGED_REF ? 8 : (width + 7) / 8;
  uint32_t nativeStride = kind == TALOS_RT_DBREG_MANAGED_REF    ? 8
                          : kind == TALOS_RT_DBREG_ARGUMENT_REF ? 32
                          : planes == 1                         ? nativeSize
                          : width == 9                          ? 2
                                                                : 16;
  put64(bytes, site + 16, nativeStride * planes);
  for (unsigned plane = 0; plane != planes * 2; ++plane) {
    size_t record = site + 24 + plane * 16;
    put32(bytes, record, plane < planes ? 2 : 3);
    put32(bytes, record + 4, (plane % planes) * stride);
    put32(bytes, record + 8, nativeSize);
    put32(bytes, record + 12,
          plane < planes ? 0 : (plane % planes) * nativeStride);
  }
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

talos_rt_status nativeOddMethod(talos_rt_context *, talos_rt_gc_lane_v1 *lane,
                                talos_rt_object_v1 *receiver,
                                const talos_rt_method_argument_v1 *arguments,
                                uint32_t count, void *result,
                                uint64_t resultSize) {
  if (!lane || !receiver || count != 2 ||
      arguments[0].size != arguments[1].size)
    return TALOS_RT_ARGUMENT_MISMATCH;
  uint64_t size = arguments[0].size;
  uint64_t stride = size == 2 ? 2 : 16;
  if (resultSize != stride * 2)
    return TALOS_RT_ARGUMENT_MISMATCH;
  // No foreign root protects the receiver: the calling bytecode frame must.
  talos_rt_status status = talos_rt_v1_gc_collect(lane);
  if (status != TALOS_RT_OK || talos_rt_v1_object_id(receiver) == 0)
    return TALOS_RT_INVALID_HANDLE;
  auto *output = static_cast<uint8_t *>(result);
  std::memset(output, 0xff, resultSize);
  output[0] = *static_cast<const uint8_t *>(arguments[0].data) ^ 0x0f;
  output[stride] = *static_cast<const uint8_t *>(arguments[1].data) ^ 0x03;
  return TALOS_RT_OK;
}

TEST(DesignBytecode, NativeMethodsKeepDispatchPlanesAndReceiverRoots) {
  for (bool interfaceCall : {false, true}) {
    for (uint32_t width : {9u, 65u}) {
      for (bool native : {false, true}) {
        SCOPED_TRACE(::testing::Message()
                     << interfaceCall << '/' << width << '/' << native);
        Fixture fixture;
        fixture.bytecode = makeNativeMethodBytecode(interfaceCall, width);
        fixture.execution.bytecode = fixture.bytecode.data();
        fixture.execution.bytecode_size = fixture.bytecode.size();
        fixture.execution.checksum = imageChecksum(fixture.bytecode);
        talos_rt_context *context = nullptr;
        ASSERT_EQ(
            talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
        talos_rt_gc_lane_v1 *lane = nullptr;
        ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
        ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
        const uint64_t signatures[] = {17};
        const talos_rt_interface_descriptor_v1 interface{3, signatures, 1,
                                                         nullptr, 0};
        talos_rt_method_descriptor_v1 baseMethod{
            17, TALOS_RT_METHOD_PURE, 1, nullptr, nullptr, 0, nullptr};
        talos_rt_class_descriptor_v1 base{};
        base.version = TALOS_RT_VERSION;
        base.flags = TALOS_RT_CLASS_ABSTRACT;
        base.class_id = 1;
        base.instance_size = 8;
        base.instance_alignment = 8;
        base.interfaces = &interface;
        base.interface_count = 1;
        base.methods = &baseMethod;
        base.method_count = 1;
        talos_rt_method_descriptor_v1 method{
            17, 0, 1, native ? nativeOddMethod : nullptr, nullptr, 0, nullptr};
        talos_rt_class_descriptor_v1 derived = base;
        derived.flags = 0;
        derived.class_id = 2;
        derived.base = &base;
        derived.interfaces = nullptr;
        derived.interface_count = 0;
        derived.methods = &method;
        ASSERT_EQ(talos_rt_v1_class_register(context, &base), TALOS_RT_OK);
        ASSERT_EQ(talos_rt_v1_class_register(context, &derived), TALOS_RT_OK);
        talos_rt_object_v1 *receiver = nullptr;
        ASSERT_EQ(talos_rt_v1_object_allocate(lane, &derived, &receiver),
                  TALOS_RT_OK);
        // The executor enters its own managed lane. Leave the allocating lane
        // first so the callee's collection need not wait for an idle lane on
        // this same thread.
        ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
        uint32_t limbs = (width + 63) / 64;
        std::array<uint64_t, 24> frame{};
        frame[0] = talos_rt_managed_word_from_object(receiver);
        frame[1] = 0x55;
        frame[1 + limbs] = 0xa0;
        talos_rt_fragment_action_v1 action{};
        ASSERT_EQ(talos_rt_execute_design_bytecode(
                      fixture.entry, context, frame.data(), sizeof(frame),
                      8 + limbs * 32, 40 + limbs * 32, 0, 0, &action),
                  TALOS_RT_OK);
        EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
        EXPECT_EQ(frame[1 + limbs * 2],
                  native ? (width == 9 ? 0x15a : UINT64_C(0xffffffffffffff5a))
                         : 0x55);
        EXPECT_EQ(frame[1 + limbs * 3],
                  native ? (width == 9 ? 0x1a3 : UINT64_C(0xffffffffffffffa3))
                         : 0xa0);
        if (width == 65) {
          EXPECT_EQ(frame[2 + limbs * 2], native ? 1u : 0u);
          EXPECT_EQ(frame[2 + limbs * 3], native ? 1u : 0u);
        }
        frame[0] = 0;
        EXPECT_NE(talos_rt_execute_design_bytecode(
                      fixture.entry, context, frame.data(), sizeof(frame),
                      8 + limbs * 32, 40 + limbs * 32, 0, 0, &action),
                  TALOS_RT_OK);
        ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
        talos_rt_v1_context_destroy(context);
      }
    }
  }
}

TEST(DesignBytecode, NativeMethodsMarshalManagedArgumentsAndReals) {
  for (bool managed : {false, true}) {
    SCOPED_TRACE(managed);
    Fixture fixture;
    fixture.bytecode = makeNativeMethodBytecode(
        false, 64, managed ? TALOS_RT_DBREG_MANAGED : TALOS_RT_DBREG_REAL64);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    talos_rt_gc_lane_v1 *lane = nullptr;
    ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
    talos_rt_method_descriptor_v1 method{17, 0, 1, nullptr, nullptr, 0,
                                         nullptr};
    if (managed)
      method.native_entry =
          +[](talos_rt_context *, talos_rt_gc_lane_v1 *lane,
              talos_rt_object_v1 *,
              const talos_rt_method_argument_v1 *arguments, uint32_t count,
              void *result, uint64_t size) -> talos_rt_status {
        if (count != 1 || arguments[0].size != 8 || size != 8)
          return TALOS_RT_ARGUMENT_MISMATCH;
        talos_rt_status status = talos_rt_v1_gc_collect(lane);
        if (status != TALOS_RT_OK)
          return status;
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, arguments[0].data, 8);
        if (talos_rt_v1_object_id(talos_rt_object_from_managed_word(word)) == 0)
          return TALOS_RT_INVALID_HANDLE;
        std::memcpy(result, &word, 8);
        return TALOS_RT_OK;
      };
    else
      method.native_entry =
          +[](talos_rt_context *, talos_rt_gc_lane_v1 *, talos_rt_object_v1 *,
              const talos_rt_method_argument_v1 *arguments, uint32_t count,
              void *result, uint64_t size) -> talos_rt_status {
        if (count != 1 || arguments[0].size != 8 || size != 8)
          return TALOS_RT_ARGUMENT_MISMATCH;
        double value;
        std::memcpy(&value, arguments[0].data, 8);
        value *= 2;
        std::memcpy(result, &value, 8);
        return TALOS_RT_OK;
      };
    talos_rt_class_descriptor_v1 descriptor{};
    descriptor.version = TALOS_RT_VERSION;
    descriptor.class_id = 1;
    descriptor.instance_size = 8;
    descriptor.instance_alignment = 8;
    descriptor.methods = &method;
    descriptor.method_count = 1;
    ASSERT_EQ(talos_rt_v1_class_register(context, &descriptor), TALOS_RT_OK);
    talos_rt_object_v1 *receiver = nullptr, *argument = nullptr;
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptor, &receiver),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 receiverRoot{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &receiverRoot, &receiver),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptor, &argument),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &receiverRoot), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
    std::array<uint64_t, 24> frame{};
    frame[0] = talos_rt_managed_word_from_object(receiver);
    if (managed)
      frame[1] = talos_rt_managed_word_from_object(argument);
    else {
      double input = 3.25;
      std::memcpy(&frame[1], &input, 8);
    }
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                               frame.data(), sizeof(frame), 40,
                                               72, 0, 0, &action),
              TALOS_RT_OK);
    if (managed)
      EXPECT_EQ(frame[3], frame[1]);
    else {
      double result;
      std::memcpy(&result, &frame[3], 8);
      EXPECT_EQ(result, 6.5);
    }
    ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, NativeMethodsKeepStringsAliveAcrossCollection) {
  Fixture fixture;
  fixture.bytecode = makeNativeMethodBytecode(false, 64, TALOS_RT_DBREG_STRING);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  auto entry =
      +[](talos_rt_context *, talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *,
          const talos_rt_method_argument_v1 *arguments, uint32_t count,
          void *result, uint64_t size) -> talos_rt_status {
    if (count != 1 || arguments[0].size != 8 || size != 8)
      return TALOS_RT_ARGUMENT_MISMATCH;
    talos_rt_status status = talos_rt_v1_gc_collect(lane);
    if (status != TALOS_RT_OK)
      return status;
    talos_rt_string_v1 input;
    std::memcpy(&input, arguments[0].data, 8);
    if (talos_rt_v1_string_length(input) != 32)
      return TALOS_RT_INVALID_HANDLE;
    talos_rt_string_v1 output;
    status = talos_rt_v1_string_concat(lane, input, input, &output);
    std::memcpy(result, &output, 8);
    return status;
  };
  talos_rt_method_descriptor_v1 method{17, 0, 1, entry, nullptr, 0, nullptr};
  talos_rt_class_descriptor_v1 owner{};
  owner.version = TALOS_RT_VERSION;
  owner.class_id = 1;
  owner.instance_size = 8;
  owner.instance_alignment = 8;
  owner.methods = &method;
  owner.method_count = 1;
  ASSERT_EQ(talos_rt_v1_class_register(context, &owner), TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  talos_rt_object_v1 *receiver = nullptr;
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &owner, &receiver), TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &receiver), TALOS_RT_OK);
  talos_rt_string_v1 input;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "0123456789abcdef0123456789abcdef",
                                      32, &input),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  std::array<uint64_t, 24> frame{};
  frame[0] = talos_rt_managed_word_from_object(receiver);
  std::memcpy(&frame[1], &input, 8);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                             frame.data(), sizeof(frame), 40,
                                             72, 0, 0, &action),
            TALOS_RT_OK);
  talos_rt_string_v1 output;
  std::memcpy(&output, &frame[3], 8);
  EXPECT_EQ(talos_rt_v1_string_length(output), 64u);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, NativeMethodsPreserveManagedAndArgumentReferenceAliases) {
  for (bool argumentReference : {false, true}) {
    SCOPED_TRACE(argumentReference);
    Fixture fixture;
    fixture.bytecode = makeNativeMethodBytecode(
        false, argumentReference ? 192 : 128,
        argumentReference ? TALOS_RT_DBREG_ARGUMENT_REF
                          : TALOS_RT_DBREG_MANAGED_REF);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    auto entry =
        +[](talos_rt_context *context, talos_rt_gc_lane_v1 *lane,
            talos_rt_object_v1 *, const talos_rt_method_argument_v1 *arguments,
            uint32_t count, void *result, uint64_t size) -> talos_rt_status {
      if ((count != 1 && count != 2) ||
          (count == 1 ? arguments[0].size != 24 || size != 32
                      : arguments[0].size != 8 || arguments[1].size != 8 ||
                            size != 16))
        return TALOS_RT_ARGUMENT_MISMATCH;
      talos_rt_status status = talos_rt_v1_gc_collect(lane);
      if (status != TALOS_RT_OK)
        return status;
      uint64_t words[3]{};
      std::memcpy(words, arguments[0].data, count == 1 ? 24 : 8);
      if (count == 2)
        std::memcpy(words + 1, arguments[1].data, 8);
      if (count == 1 && words[2] != 1)
        return TALOS_RT_INVALID_ARGUMENT;
      auto *owner = talos_rt_object_from_managed_word(words[0]);
      uint64_t value = 42;
      status = talos_rt_v1_argument_ref_store(
          context, nullptr, nullptr, 0, owner, words[1], 1, 64, 8, 0,
          TALOS_RT_ARGUMENT_VALUE_BITS, &value, nullptr);
      if (status != TALOS_RT_OK)
        return status;
      std::memcpy(result, words, count == 1 ? 24 : 16);
      return TALOS_RT_OK;
    };
    talos_rt_method_descriptor_v1 method{17, 0, 1, entry, nullptr, 0, nullptr};
    talos_rt_class_descriptor_v1 owner{};
    owner.version = TALOS_RT_VERSION;
    owner.class_id = 1;
    owner.instance_size = 16;
    owner.instance_alignment = 8;
    owner.methods = &method;
    owner.method_count = 1;
    ASSERT_EQ(talos_rt_v1_class_register(context, &owner), TALOS_RT_OK);
    talos_rt_gc_lane_v1 *lane = nullptr;
    ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
    talos_rt_object_v1 *receiver = nullptr;
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, &owner, &receiver),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 receiverRoot{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &receiverRoot, &receiver),
              TALOS_RT_OK);
    talos_rt_object_v1 *referenceOwner = nullptr;
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, &owner, &referenceOwner),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &receiverRoot), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
    std::array<uint64_t, 40> frame{};
    frame[0] = talos_rt_managed_word_from_object(receiver);
    frame[1] = talos_rt_managed_word_from_object(referenceOwner);
    frame[2] = 8;
    frame[3] = 1;
    uint32_t stride = argumentReference ? 24 : 8;
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_execute_design_bytecode(
                  fixture.entry, context, frame.data(), sizeof(frame),
                  8 + stride * 4, 40 + stride * 4, 0, 0, &action),
              TALOS_RT_OK);
    uint32_t result = 1 + stride / 4;
    EXPECT_EQ(frame[result], frame[1]);
    EXPECT_EQ(frame[result + 1], 8u);
    uint64_t value = 0;
    ASSERT_EQ(talos_rt_v1_argument_ref_load(
                  context, nullptr, nullptr, 0, referenceOwner, 8, 1, 64, 8, 0,
                  TALOS_RT_ARGUMENT_VALUE_BITS, &value, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(value, 42u);
    ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
    talos_rt_v1_context_destroy(context);
  }
}

std::vector<uint8_t> makeNativeStateReferenceMethodBytecode(unsigned kind) {
  constexpr size_t functions = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layouts = functions + 2 * 96;
  constexpr size_t code = layouts + layoutTableSize(5);
  constexpr size_t operands = code + 12 * 32;
  constexpr size_t constants = operands + 6 * 8;
  constexpr size_t site = constants + 40;
  constexpr size_t continuations = site + 24 + 2 * 16;
  std::vector<uint8_t> bytes(continuations + 2 * 24, 0);
  std::memcpy(bytes.data(), TALOS_RT_DESIGN_BYTECODE_MAGIC, 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functions);
  put64(bytes, 48, 2);
  put64(bytes, 56, layouts);
  put64(bytes, 64, 5);
  putShapeTable(bytes, layouts, 5);
  put64(bytes, 72, code);
  put64(bytes, 80, 12);
  put64(bytes, 88, operands);
  put64(bytes, 96, 6);
  put64(bytes, 104, constants);
  put64(bytes, 112, continuations - constants);
  put64(bytes, 120, continuations);
  put64(bytes, 128, 2);
  for (size_t offset = 136; offset < 200; offset += 16)
    put64(bytes, offset, bytes.size());
  for (unsigned index = 0; index != 2; ++index) {
    size_t function = functions + index * 96;
    put64(bytes, function, index + 1);
    put64(bytes, function + 16, index ? 7 : 0);
    put64(bytes, function + 24, index ? 5 : 7);
    put64(bytes, function + 40, 5);
    put32(bytes, function + 48, index ? 3 : 0);
    put32(bytes, function + 52, index ? 1 : 0);
    put64(bytes, function + 56, 88);
    put64(bytes, function + 64, 8);
    put64(bytes, function + 72, index);
    put64(bytes, function + 80, 1);
    put64(bytes, function + 88,
          index ? 0 : TALOS_RT_DESIGN_FUNCTION_PROCESS | (uint64_t{40} << 1));
    put32(bytes, continuations + index * 24, index);
    put64(bytes, continuations + index * 24 + 8, index ? 7 : 0);
  }
  putLayout(bytes, layouts, 5, 0, TALOS_RT_DBREG_HANDLE, 256, 0, 32);
  putLayout(bytes, layouts, 5, 1, TALOS_RT_DBREG_MANAGED, 64, 32, 8,
            TALOS_RT_DBREG_CLASS_HANDLE);
  putLayout(bytes, layouts, 5, 2, TALOS_RT_DBREG_HANDLE, 256, 40, 32);
  putLayout(bytes, layouts, 5, 3, TALOS_RT_DBREG_BITS, 64, 72, 8);
  putLayout(bytes, layouts, 5, 4, TALOS_RT_DBREG_BITS, 64, 80, 8);
  uint32_t maps[][2] = {{0, 0}, {1, 1}, {2, 2}, {3, 3}, {3, 0}, {3, 3}};
  for (unsigned index = 0; index != 6; ++index) {
    put32(bytes, operands + index * 8, maps[index][0]);
    put32(bytes, operands + index * 8 + 4, maps[index][1]);
  }
  instruction(bytes, code, 0, TALOS_RT_DB_CONSTANT);
  instruction(bytes, code, 1, TALOS_RT_DB_LOAD_FRAME, 0, 1);
  instruction(bytes, code, 2, TALOS_RT_DB_LOAD_FRAME, 0, 4, 0, 0, 0, 0, 16);
  if (kind == 2)
    instruction(bytes, code, 3, TALOS_RT_DB_MAKE_LOCAL_HANDLE, 0, 2, 4);
  else if (kind == 3)
    instruction(bytes, code, 3, TALOS_RT_DB_MAKE_HANDLE, 0, 2,
                TALOS_RT_DESCRIPTOR_STORAGE, 32);
  else
    instruction(bytes, code, 3, TALOS_RT_DB_LOAD_FRAME,
                TALOS_RT_DESCRIPTOR_STORAGE, 2, 0, 0, 0, 64, 8);
  instruction(bytes, code, 4, TALOS_RT_DB_NATIVE_VIRTUAL_CALL, 1, 0, 1, 0, 3,
              40, 17);
  instruction(bytes, code, 5, TALOS_RT_DB_STORE_FRAME, 0, 0, 3, 0, 0, 0, 24);
  instruction(bytes, code, 6, TALOS_RT_DB_TERMINATE);
  instruction(bytes, code, 7, TALOS_RT_DB_LOAD_STATE, 0, 3, 2);
  instruction(bytes, code, 8, TALOS_RT_DB_CONSTANT, 0, 4, 0, 0, 0, 0, 32);
  instruction(bytes, code, 9, TALOS_RT_DB_ADD, 0, 3, 3, 4);
  instruction(bytes, code, 10, TALOS_RT_DB_STORE_STATE, 0, 0, 2, 3);
  instruction(bytes, code, 11, TALOS_RT_DB_RETURN, 0, 0, 5, 1);
  put64(bytes, constants + 32, 1);
  put32(bytes, site, 3);
  put32(bytes, site + 4, 1);
  put32(bytes, site + 8, 1);
  put32(bytes, site + 12, 1);
  put64(bytes, site + 16, 8);
  put32(bytes, site + 24, 2);
  put32(bytes, site + 32, 8);
  put32(bytes, site + 36, 64);
  put32(bytes, site + 40, 3);
  put32(bytes, site + 48, 8);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

talos_rt_status
nativeStateReferenceMethod(talos_rt_context *context, talos_rt_gc_lane_v1 *lane,
                           talos_rt_object_v1 *receiver,
                           const talos_rt_method_argument_v1 *arguments,
                           uint32_t count, void *result, uint64_t resultSize) {
  if (count != 1 || arguments[0].size != 8 || resultSize != 8)
    return TALOS_RT_ARGUMENT_MISMATCH;
  talos_rt_status status = talos_rt_v1_gc_collect(lane);
  if (status != TALOS_RT_OK)
    return status;
  auto *plane = reinterpret_cast<uint8_t *>(context->stateValue.data());
  uint64_t handle, value = 0;
  std::memcpy(&handle, arguments[0].data, 8);
  status =
      talos_rt_v1_native_state_load_plane(context, plane, 65, handle, 64, 0, 0,
                                          reinterpret_cast<uint8_t *>(&value));
  if (status != TALOS_RT_OK)
    return status;
  ++value;
  uint8_t changed = 0;
  status = talos_rt_v1_native_state_store_plane(
      context, plane, 65, handle, 64, 0,
      reinterpret_cast<const uint8_t *>(&value), &changed);
  if (status != TALOS_RT_OK)
    return status;
  std::memcpy(result, &value, 8);
  uint64_t calls = 1;
  return talos_rt_v1_object_write(receiver, 8, &calls, 8);
}

TEST(DesignBytecode, NativeMethodsPreserveStateViewsAndLocalFallback) {
  for (unsigned kind = 0; kind != 4; ++kind) {
    for (bool native : {false, true}) {
      SCOPED_TRACE(::testing::Message() << kind << '/' << native);
      Fixture fixture;
      fixture.bytecode = makeNativeStateReferenceMethodBytecode(kind);
      fixture.execution.bytecode = fixture.bytecode.data();
      fixture.execution.bytecode_size = fixture.bytecode.size();
      fixture.execution.checksum = imageChecksum(fixture.bytecode);
      talos_rt_context *context = nullptr;
      ASSERT_EQ(
          talos_rt_v1_context_create_for_design(&fixture.execution, &context),
          TALOS_RT_OK);
      std::array<uint64_t, 2> initial{0x123456789abcdef0, 1};
      std::memcpy(context->stateValue.data(), initial.data(), 16);
      std::memset(context->stateUnknown.data(), 0, 16);
      uint64_t root = 0;
      std::array<uint64_t, 2> unknown{};
      if (kind == 1)
        ASSERT_EQ(talos_rt_v1_native_state_alloc(
                      context, 80,
                      reinterpret_cast<const uint8_t *>(initial.data()),
                      reinterpret_cast<const uint8_t *>(unknown.data()), &root),
                  TALOS_RT_OK);
      uint64_t handle =
          talos_rt_v1_native_handle_offset(root, kind == 1 ? 5 : 1);
      uint64_t expected = kind == 2 ? 13
                          : kind == 3
                              ? initial[0] & UINT32_MAX
                              : (initial[0] >> (kind == 1 ? 5 : 1)) |
                                    (initial[1] << (kind == 1 ? 59 : 63));
      talos_rt_method_descriptor_v1 method{
          17, 0, 1, native ? nativeStateReferenceMethod : nullptr, nullptr, 0,
          nullptr};
      talos_rt_class_descriptor_v1 descriptor{};
      descriptor.version = TALOS_RT_VERSION;
      descriptor.class_id = 1;
      descriptor.instance_size = 16;
      descriptor.instance_alignment = 8;
      descriptor.methods = &method;
      descriptor.method_count = 1;
      talos_rt_gc_lane_v1 *lane = nullptr;
      ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
      talos_rt_object_v1 *receiver = nullptr;
      ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptor, &receiver),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
      std::array<uint64_t, 16> frame{};
      frame[0] = talos_rt_managed_word_from_object(receiver);
      frame[1] = handle;
      frame[2] = 13;
      talos_rt_fragment_action_v1 action{};
      ASSERT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                                 frame.data(), sizeof(frame),
                                                 40, 88, 0, 0, &action),
                TALOS_RT_OK);
      EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
      EXPECT_EQ(frame[3], expected + 1);
      if (kind == 2)
        EXPECT_EQ(frame[15], 14u);
      uint64_t calls = 0;
      ASSERT_EQ(talos_rt_v1_object_read(receiver, 8, &calls, 8), TALOS_RT_OK);
      EXPECT_EQ(calls, native && kind < 2 ? 1u : 0u);
      if (kind != 2) {
        std::array<uint64_t, 2> after{};
        ASSERT_EQ(
            talos_rt_v1_native_state_load_plane(
                context,
                reinterpret_cast<const uint8_t *>(context->stateValue.data()),
                65, root, kind == 1 ? 80 : 65, 0, 0,
                reinterpret_cast<uint8_t *>(after.data())),
            TALOS_RT_OK);
        if (kind == 3) {
          EXPECT_EQ(after[0] & ~uint64_t{UINT32_MAX},
                    initial[0] & ~uint64_t{UINT32_MAX});
          EXPECT_EQ(after[1], initial[1]);
        } else {
          unsigned shift = kind == 1 ? 5 : 1;
          EXPECT_EQ(after[0] & ((uint64_t{1} << shift) - 1),
                    initial[0] & ((uint64_t{1} << shift) - 1));
        }
        if (kind == 1) {
          EXPECT_EQ(after[1] & ~UINT64_C(31), initial[1] & ~UINT64_C(31));
          ASSERT_EQ(talos_rt_v1_native_state_release(context, root, 0),
                    TALOS_RT_OK);
          EXPECT_EQ(
              talos_rt_v1_native_state_load_plane(
                  context,
                  reinterpret_cast<const uint8_t *>(context->stateValue.data()),
                  65, root, 80, 0, 0,
                  reinterpret_cast<uint8_t *>(after.data())),
              TALOS_RT_INVALID_HANDLE);
        }
      }
      ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
      talos_rt_v1_context_destroy(context);
    }
  }
}

TEST(DesignBytecode, RejectsMalformedNativeStateReferencePlans) {
  for (unsigned mutation = 0; mutation != 4; ++mutation) {
    SCOPED_TRACE(mutation);
    Fixture fixture;
    fixture.bytecode = makeNativeStateReferenceMethodBytecode(0);
    size_t site = get64(fixture.bytecode, 104) + 40;
    size_t offset = mutation == 0   ? 12
                    : mutation == 1 ? 36
                    : mutation == 2 ? 32
                                    : 28;
    put32(fixture.bytecode, site + offset,
          mutation < 2    ? 0
          : mutation == 2 ? 32
                          : 8);
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    uint64_t scratchSize = 0, scratchAlignment = 0;
    EXPECT_EQ(talos_rt_validate_design_bytecode(
                  fixture.entry, nullptr, &scratchSize, &scratchAlignment),
              TALOS_RT_INVALID_BYTECODE);
  }
}

// A bytecode thread calls a task with a state subview and two physical
// four-state planes. Native execution and retained activation fallback must
// reach the same canonical continuation and balance automatic references.
std::vector<uint8_t> makeNativeTaskBytecode(unsigned dispatch) {
  bool staticMethod = dispatch == 3;
  uint32_t arguments = staticMethod ? 3 : 4;
  uint32_t layoutCount = staticMethod ? 11 : 6;
  constexpr size_t functions = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layouts = functions + 2 * 96;
  size_t code = layouts + layoutTableSize(layoutCount);
  size_t operands = code + 18 * 32;
  size_t constants = operands + (arguments + 1) * 8;
  size_t site = constants + 40;
  size_t continuations = site + 32 + 3 * 16;
  size_t captures = continuations + 3 * 24;
  std::vector<uint8_t> bytes(captures + arguments * 32, 0);
  std::memcpy(bytes.data(), TALOS_RT_DESIGN_BYTECODE_MAGIC, 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  for (auto [offset, value] : {std::pair<size_t, size_t>{40, functions},
                               {48, 2},
                               {56, layouts},
                               {64, layoutCount},
                               {72, code},
                               {80, 18},
                               {88, operands},
                               {96, arguments + 1},
                               {104, constants},
                               {112, continuations - constants},
                               {120, continuations},
                               {128, 3},
                               {136, captures},
                               {152, captures},
                               {168, captures},
                               {176, arguments},
                               {184, bytes.size()}})
    put64(bytes, offset, value);
  putShapeTable(bytes, layouts, layoutCount);
  for (uint32_t index = 0; index != 2; ++index) {
    size_t function = functions + index * 96;
    put64(bytes, function, index + 1);
    put64(bytes, function + 16, index ? 9 : 0);
    put64(bytes, function + 24, 9);
    put64(bytes, function + 32, index && staticMethod ? 6 : 0);
    put64(bytes, function + 40, index && staticMethod ? 5 : 6);
    put32(bytes, function + 48, index ? arguments : 0);
    put64(bytes, function + 56, index && staticMethod ? 96 : 104);
    put64(bytes, function + 64, 8);
    put64(bytes, function + 72, index ? 2 : 0);
    put64(bytes, function + 80, index ? 1 : 2);
    put64(bytes, function + 88,
          TALOS_RT_DESIGN_FUNCTION_PROCESS |
              (uint64_t{index ? (staticMethod ? 24u : 32u) : 48u} << 1));
  }
  auto layout = [&](unsigned index, uint8_t kind, uint32_t width,
                    uint32_t offset, uint64_t size) {
    putLayout(bytes, layouts, layoutCount, index, kind, width, offset, size,
              kind == TALOS_RT_DBREG_MANAGED ? TALOS_RT_DBREG_CLASS_HANDLE : 0);
  };
  layout(0, TALOS_RT_DBREG_HANDLE, 256, 0, 32);
  layout(1, TALOS_RT_DBREG_MANAGED, 64, 32, 8);
  layout(2, TALOS_RT_DBREG_HANDLE, 256, 40, 32);
  layout(3, TALOS_RT_DBREG_LOGIC, 9, 72, 16);
  layout(4, TALOS_RT_DBREG_BITS, 64, 88, 8);
  layout(5, TALOS_RT_DBREG_BITS, 64, 96, 8);
  if (staticMethod) {
    layout(6, TALOS_RT_DBREG_HANDLE, 256, 0, 32);
    layout(7, TALOS_RT_DBREG_HANDLE, 256, 32, 32);
    layout(8, TALOS_RT_DBREG_LOGIC, 9, 64, 16);
    layout(9, TALOS_RT_DBREG_BITS, 64, 80, 8);
    layout(10, TALOS_RT_DBREG_BITS, 64, 88, 8);
  }
  for (uint32_t argument = 0; argument != arguments; ++argument) {
    put32(bytes, operands + argument * 8, argument);
    put32(bytes, operands + argument * 8 + 4,
          staticMethod && argument ? argument + 1 : argument);
    size_t capture = captures + argument * 32;
    put32(bytes, capture, 1);
    put32(bytes, capture + 4, argument);
    put64(bytes, capture + 8, argument ? (argument - 1) * 8 : UINT64_MAX);
    put64(bytes, capture + 16,
          argument == arguments - 1 ? (argument - 1) * 8 + 8 : UINT64_MAX);
    put64(bytes, capture + 24, argument ? 8 : 0);
  }
  put32(bytes, operands + arguments * 8, 3); // interface ID
  put32(bytes, operands + arguments * 8 + 4, 0);
  instruction(bytes, code, 0, TALOS_RT_DB_CONSTANT);
  instruction(bytes, code, 1, TALOS_RT_DB_LOAD_FRAME, 0, 1);
  instruction(bytes, code, 2, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 2, 0, 0, 0, 64, 8);
  instruction(bytes, code, 3, TALOS_RT_DB_LOAD_FRAME, 0, 3, 0, 0, 0, 0, 16);
  instruction(bytes, code, 4,
              dispatch == 1   ? TALOS_RT_DB_NATIVE_VIRTUAL_TASK_CALL
              : dispatch == 2 ? TALOS_RT_DB_NATIVE_INTERFACE_TASK_CALL
                              : TALOS_RT_DB_NATIVE_DIRECT_TASK_CALL,
              0,
              dispatch == 1   ? 0
              : dispatch == 2 ? arguments
                              : 1,
              staticMethod ? UINT32_MAX : 1, 0, arguments, 40,
              dispatch == 1 || dispatch == 2 ? 17 : 1);
  instruction(bytes, code, 5, TALOS_RT_DB_LOAD_FRAME, 0, 4, 0, 0, 0, 0, 32);
  instruction(bytes, code, 6, TALOS_RT_DB_MAKE_HANDLE, 0, 2,
              TALOS_RT_DESCRIPTOR_STORAGE, 64);
  instruction(bytes, code, 7, TALOS_RT_DB_STORE_STATE, 0, 0, 2, 4);
  instruction(bytes, code, 8, TALOS_RT_DB_TERMINATE);
  uint32_t reference = staticMethod ? 1 : 2;
  uint32_t logic = reference + 1, working = reference + 2, one = reference + 3;
  instruction(bytes, code, 9, TALOS_RT_DB_CONSTANT);
  instruction(bytes, code, 10,
              staticMethod ? TALOS_RT_DB_NOP : TALOS_RT_DB_LOAD_FRAME, 0,
              staticMethod ? 0 : 1);
  instruction(bytes, code, 11, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, reference, 0, 0, 0, 64,
              staticMethod ? 0 : 8);
  instruction(bytes, code, 12, TALOS_RT_DB_LOAD_FRAME, 0, logic, 0, 0, 0, 0,
              staticMethod ? 8 : 16);
  instruction(bytes, code, 13, TALOS_RT_DB_LOAD_STATE, 0, working, reference);
  instruction(bytes, code, 14, TALOS_RT_DB_CONSTANT, 0, one, 0, 0, 0, 0, 32);
  instruction(bytes, code, 15, TALOS_RT_DB_ADD, 0, working, working, one);
  instruction(bytes, code, 16, TALOS_RT_DB_STORE_STATE, 0, 0, reference,
              working);
  instruction(bytes, code, 17, TALOS_RT_DB_TERMINATE);
  put64(bytes, constants + 32, 1);
  put32(bytes, site + 4, 3);
  put32(bytes, site + 12, 1);
  put64(bytes, site + 24, 1); // ordinal, not the cross-tier ID 77
  for (unsigned plane = 0; plane != 3; ++plane) {
    size_t record = site + 32 + plane * 16;
    put32(bytes, record, plane ? 3 : 2);
    put32(bytes, record + 4, plane == 2 ? 8 : 0);
    put32(bytes, record + 8, plane ? 2 : 8);
    put32(bytes, record + 12, plane ? 0 : 64);
  }
  put64(bytes, continuations + 24 + 8, 5);
  put32(bytes, continuations + 24 + 4, 77);
  put32(bytes, continuations + 48, 1);
  put64(bytes, continuations + 48 + 8, 9);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

talos_rt_status
nativeSynchronousTask(talos_rt_context *context, talos_rt_gc_lane_v1 *lane,
                      talos_rt_object_v1 *receiver,
                      const talos_rt_method_argument_v1 *arguments,
                      uint32_t count, void *, uint64_t resultSize) {
  if (!lane || count != 3 || resultSize || arguments[0].size != 8 ||
      arguments[1].size != 2 || arguments[2].size != 2)
    return TALOS_RT_ARGUMENT_MISMATCH;
  uint16_t valuePlane, unknownPlane;
  std::memcpy(&valuePlane, arguments[1].data, 2);
  std::memcpy(&unknownPlane, arguments[2].data, 2);
  if (valuePlane != 0x155 || unknownPlane != 0xa0)
    return TALOS_RT_ARGUMENT_MISMATCH;
  uint64_t reference, value = 0;
  std::memcpy(&reference, arguments[0].data, 8);
  talos_rt_status status = talos_rt_v1_native_state_retain(context, reference);
  if (status != TALOS_RT_OK)
    return status;
  status = talos_rt_v1_gc_collect(lane);
  if (status == TALOS_RT_OK && receiver && !talos_rt_v1_object_id(receiver))
    status = TALOS_RT_INVALID_HANDLE;
  auto *state = reinterpret_cast<uint8_t *>(context->stateValue.data());
  if (status == TALOS_RT_OK)
    status = talos_rt_v1_native_state_load_plane(
        context, state, 65, reference, 64, 0, 0,
        reinterpret_cast<uint8_t *>(&value));
  if (status == TALOS_RT_OK) {
    ++value;
    uint8_t changed = 0;
    status = talos_rt_v1_native_state_store_plane(
        context, state, 65, reference, 64, 0,
        reinterpret_cast<const uint8_t *>(&value), &changed);
  }
  auto released = talos_rt_v1_native_state_release(context, reference, 0);
  return status == TALOS_RT_OK ? released : status;
}

TEST(DesignBytecode,
     NativeTasksKeepDispatchContinuationsAndReferenceOwnership) {
  for (unsigned dispatch = 0; dispatch != 4; ++dispatch) {
    for (bool native : {false, true}) {
      SCOPED_TRACE(::testing::Message() << dispatch << '/' << native);
      Fixture fixture;
      fixture.bytecode = makeNativeTaskBytecode(dispatch);
      fixture.execution.bytecode = fixture.bytecode.data();
      fixture.execution.bytecode_size = fixture.bytecode.size();
      fixture.execution.checksum = imageChecksum(fixture.bytecode);
      uint64_t scratchSize = 0, scratchAlignment = 0;
      ASSERT_EQ(talos_rt_validate_design_bytecode(
                    fixture.entry, nullptr, &scratchSize, &scratchAlignment),
                TALOS_RT_OK);
      talos_rt_context *context = nullptr;
      ASSERT_EQ(
          talos_rt_v1_context_create_for_design(&fixture.execution, &context),
          TALOS_RT_OK);
      auto wrongEntry =
          +[](talos_rt_context *, talos_rt_gc_lane_v1 *, talos_rt_object_v1 *,
              const talos_rt_method_argument_v1 *, uint32_t, void *,
              uint64_t) -> talos_rt_status {
        return TALOS_RT_INVALID_ARGUMENT;
      };
      const uint64_t signatures[] = {17};
      talos_rt_interface_descriptor_v1 interface{3, signatures, 1, nullptr, 0};
      talos_rt_method_descriptor_v1 baseMethod{
          17, TALOS_RT_METHOD_TASK, 1, wrongEntry, nullptr, 0, wrongEntry};
      talos_rt_method_descriptor_v1 method = baseMethod;
      method.native_sync_entry = native ? nativeSynchronousTask : nullptr;
      uint32_t flags =
          TALOS_RT_METHOD_TASK | (dispatch == 3 ? TALOS_RT_METHOD_STATIC : 0);
      talos_rt_direct_method_v1 exact{1, flags, nullptr, nativeSynchronousTask};
      talos_rt_direct_method_v1 override{1, flags, nullptr, wrongEntry};
      talos_rt_class_descriptor_v1 base{};
      base.version = TALOS_RT_VERSION;
      base.class_id = 1;
      base.instance_size = 8;
      base.instance_alignment = 8;
      base.methods = &baseMethod;
      base.method_count = 1;
      base.interfaces = &interface;
      base.interface_count = 1;
      base.direct_methods = native ? &exact : nullptr;
      base.direct_method_count = native ? 1 : 0;
      talos_rt_class_descriptor_v1 derived = base;
      derived.class_id = 2;
      derived.base = &base;
      derived.methods = &method;
      derived.interfaces = nullptr;
      derived.interface_count = 0;
      derived.direct_methods = &override;
      derived.direct_method_count = 1;
      ASSERT_EQ(talos_rt_v1_class_register(context, &base), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_class_register(context, &derived), TALOS_RT_OK);
      talos_rt_gc_lane_v1 *lane = nullptr;
      ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
      talos_rt_object_v1 *receiver = nullptr;
      ASSERT_EQ(talos_rt_v1_object_allocate(lane, &derived, &receiver),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
      std::array<uint64_t, 2> initial{0x123456789abcdef0, 1}, unknown{};
      uint64_t reference = 0;
      ASSERT_EQ(
          talos_rt_v1_native_state_alloc(
              context, 80, reinterpret_cast<const uint8_t *>(initial.data()),
              reinterpret_cast<const uint8_t *>(unknown.data()), &reference),
          TALOS_RT_OK);
      uint64_t handle = talos_rt_v1_native_handle_offset(reference, 5);
      ScheduledDesignTask task;
      task.id = 1;
      task.function = 0;
      task.frame.resize(48 + scratchSize);
      task.scratchOffset = 48;
      task.scratchSize = scratchSize;
      task.started = true;
      task.urgent = true;
      task.queuedRegion = TALOS_RT_REGION_ACTIVE;
      uint64_t values[] = {talos_rt_managed_word_from_object(receiver), handle,
                           0x155, 0xa0, 0x5a};
      std::memcpy(task.frame.data(), values, sizeof(values));
      context->scheduledDesignTaskIndices.emplace(task.id, 0);
      context->designPollCandidates.insert(task.id);
      context->scheduledDesignTasks.push_back(std::move(task));
      unsigned steps = 0;
      do {
        bool progress = false;
        ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                               UINT64_MAX, &progress),
                  TALOS_RT_OK);
        ASSERT_TRUE(progress);
        ASSERT_LE(++steps, 3u);
        if (!native && steps == 1) {
          ASSERT_EQ(context->scheduledDesignTasks.size(), 1u);
          const auto &activation = context->scheduledDesignTasks.front();
          EXPECT_EQ(activation.function, 1u);
          ASSERT_EQ(activation.callers.size(), 1u);
          EXPECT_EQ(activation.callers.front().continuation, 77u);
        }
      } while (!context->scheduledDesignTasks.empty());
      EXPECT_EQ(steps, native ? 1u : 3u);
      EXPECT_EQ(context->stateValue[0], 0x5au);
      std::array<uint64_t, 2> after{};
      ASSERT_EQ(
          talos_rt_v1_native_state_load_plane(
              context,
              reinterpret_cast<const uint8_t *>(context->stateValue.data()), 65,
              reference, 80, 0, 0, reinterpret_cast<uint8_t *>(after.data())),
          TALOS_RT_OK);
      EXPECT_EQ((after[0] >> 5) | (after[1] << 59),
                ((initial[0] >> 5) | (initial[1] << 59)) + 1);
      EXPECT_EQ(after[0] & 31u, initial[0] & 31u);
      EXPECT_EQ(after[1] & ~UINT64_C(31), initial[1] & ~UINT64_C(31));
      if (dispatch != 3) {
        std::array<uint64_t, 24> nullFrame{};
        nullFrame[1] = handle;
        nullFrame[2] = 0x155;
        nullFrame[3] = 0xa0;
        talos_rt_fragment_action_v1 action{};
        // IEEE 1800-2023 8.4: a virtual call through a null handle is
        // illegal, a direct one is not: it starts the bytecode task, which
        // this harness has no activation slot for.
        EXPECT_EQ(talos_rt_execute_design_bytecode(
                      fixture.entry, context, nullFrame.data(),
                      sizeof(nullFrame), 48, scratchSize, 0, 0, &action),
                  dispatch == 0 ? TALOS_RT_INVALID_LIFECYCLE
                                : TALOS_RT_INVALID_HANDLE);
      }
      if ((dispatch == 1 || dispatch == 2) && native) {
        // Foreign synchronous invocation uses the new task entry. Its legacy
        // activation entry above deliberately rejects this call shape.
        uint16_t valuePlane = 0x155, unknownPlane = 0xa0;
        talos_rt_method_argument_v1 arguments[] = {
            {&handle, 8}, {&valuePlane, 2}, {&unknownPlane, 2}};
        ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
        auto status =
            dispatch == 1
                ? talos_rt_v1_method_invoke(lane, receiver, 0, 17, arguments, 3,
                                            nullptr, 0)
                : talos_rt_v1_interface_method_invoke(lane, receiver, 3, 0, 17,
                                                      arguments, 3, nullptr, 0);
        EXPECT_EQ(status, TALOS_RT_OK);
        ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
      }
      ASSERT_EQ(talos_rt_v1_native_state_release(context, reference, 0),
                TALOS_RT_OK);
      EXPECT_EQ(
          talos_rt_v1_native_state_load_plane(
              context,
              reinterpret_cast<const uint8_t *>(context->stateValue.data()), 65,
              reference, 80, 0, 0, reinterpret_cast<uint8_t *>(after.data())),
          TALOS_RT_INVALID_HANDLE);
      ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
      talos_rt_v1_context_destroy(context);
    }
  }
}

TEST(DesignBytecode, RejectsMalformedNativeTaskPlans) {
  for (unsigned mutation = 0; mutation != 5; ++mutation) {
    SCOPED_TRACE(mutation);
    Fixture fixture;
    fixture.bytecode = makeNativeTaskBytecode(1);
    size_t constants = get64(fixture.bytecode, 104);
    size_t code = get64(fixture.bytecode, 72);
    if (mutation == 0)
      put64(fixture.bytecode, constants + 40 + 24, 77); // ID is not an ordinal.
    else if (mutation == 1)
      put32(fixture.bytecode, constants + 40 + 8, 1); // A task has no results.
    else if (mutation == 2)
      put64(fixture.bytecode, constants + 40 + 16, 8);
    else if (mutation == 3)
      put32(fixture.bytecode, constants + 40 + 32 + 8, 32); // Expanded raw ref.
    else
      put16(fixture.bytecode, code + 4 * 32, TALOS_RT_DB_NATIVE_VIRTUAL_CALL);
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    uint64_t scratchSize = 0, scratchAlignment = 0;
    EXPECT_EQ(talos_rt_validate_design_bytecode(
                  fixture.entry, nullptr, &scratchSize, &scratchAlignment),
              TALOS_RT_INVALID_BYTECODE);
  }
}

TEST(DesignBytecode, ExactNativeMethodsKeepBaseBindingAndFallback) {
  for (bool native : {false, true}) {
    SCOPED_TRACE(native);
    Fixture fixture;
    fixture.bytecode = makeNativeMethodBytecode(false, 9);
    instruction(fixture.bytecode, get64(fixture.bytecode, 72), 3,
                TALOS_RT_DB_NATIVE_DIRECT_CALL, 1, 1, 1, 0, 3, 32, 1);
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    auto wrongEntry =
        +[](talos_rt_context *, talos_rt_gc_lane_v1 *, talos_rt_object_v1 *,
            const talos_rt_method_argument_v1 *, uint32_t, void *,
            uint64_t) -> talos_rt_status { return TALOS_RT_INVALID_ARGUMENT; };
    talos_rt_direct_method_v1 exact{1, 0, nativeOddMethod, nullptr};
    talos_rt_direct_method_v1 override{1, 0, wrongEntry, nullptr};
    talos_rt_method_descriptor_v1 virtualOverride{
        17, 0, 1, wrongEntry, nullptr, 0, nullptr};
    talos_rt_class_descriptor_v1 base{};
    base.version = TALOS_RT_VERSION;
    base.class_id = 1;
    base.instance_size = 8;
    base.instance_alignment = 8;
    base.direct_methods = native ? &exact : nullptr;
    base.direct_method_count = native ? 1 : 0;
    talos_rt_class_descriptor_v1 derived = base;
    derived.class_id = 2;
    derived.base = &base;
    derived.methods = &virtualOverride;
    derived.method_count = 1;
    derived.direct_methods = &override;
    derived.direct_method_count = 1;
    ASSERT_EQ(talos_rt_v1_class_register(context, &base), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_class_register(context, &derived), TALOS_RT_OK);
    talos_rt_gc_lane_v1 *lane = nullptr;
    ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
    talos_rt_object_v1 *receiver = nullptr;
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, &derived, &receiver),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
    std::array<uint64_t, 24> frame{};
    frame[0] = talos_rt_managed_word_from_object(receiver);
    frame[1] = 0x55;
    frame[2] = 0xa0;
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                               frame.data(), sizeof(frame), 40,
                                               72, 0, 0, &action),
              TALOS_RT_OK);
    EXPECT_EQ(frame[3], native ? 0x15au : 0x55u);
    EXPECT_EQ(frame[4], native ? 0x1a3u : 0xa0u);
    // IEEE 1800-2023 8.4: a non-virtual call through a null handle is legal;
    // it runs the bytecode body, never the native entry.
    frame[0] = 0;
    frame[3] = frame[4] = 0;
    EXPECT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                               frame.data(), sizeof(frame), 40,
                                               72, 0, 0, &action),
              TALOS_RT_OK);
    EXPECT_EQ(frame[3], 0x55u);
    EXPECT_EQ(frame[4], 0xa0u);
    ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, StaticNativeMethodsNeedNoReceiverAndKeepFallback) {
  for (bool native : {false, true}) {
    SCOPED_TRACE(native);
    Fixture fixture;
    fixture.bytecode =
        makeNativeMethodBytecode(false, 64, TALOS_RT_DBREG_REAL64, true);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    auto entry =
        +[](talos_rt_context *, talos_rt_gc_lane_v1 *,
            talos_rt_object_v1 *receiver,
            const talos_rt_method_argument_v1 *arguments, uint32_t count,
            void *result, uint64_t size) -> talos_rt_status {
      if (receiver || count != 1 || arguments[0].size != 8 || size != 8)
        return TALOS_RT_ARGUMENT_MISMATCH;
      double value;
      std::memcpy(&value, arguments[0].data, 8);
      value *= 2;
      std::memcpy(result, &value, 8);
      return TALOS_RT_OK;
    };
    talos_rt_direct_method_v1 method{1, TALOS_RT_METHOD_STATIC, entry, nullptr};
    talos_rt_class_descriptor_v1 owner{};
    owner.version = TALOS_RT_VERSION;
    owner.class_id = 1;
    owner.instance_size = 8;
    owner.instance_alignment = 8;
    owner.direct_methods = native ? &method : nullptr;
    owner.direct_method_count = native ? 1 : 0;
    ASSERT_EQ(talos_rt_v1_class_register(context, &owner), TALOS_RT_OK);
    std::array<uint64_t, 24> frame{};
    double input = 3.25;
    std::memcpy(&frame[1], &input, 8);
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                               frame.data(), sizeof(frame), 40,
                                               72, 0, 0, &action),
              TALOS_RT_OK);
    double output;
    std::memcpy(&output, &frame[3], 8);
    EXPECT_EQ(output, native ? 6.5 : 3.25);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, RejectsMalformedNativeMethodMarshalPlans) {
  for (unsigned mutation = 0; mutation != 7; ++mutation) {
    SCOPED_TRACE(mutation);
    Fixture fixture;
    fixture.bytecode = makeNativeMethodBytecode(false, 9);
    auto &bytes = fixture.bytecode;
    size_t site = get64(bytes, 104) + 32;
    switch (mutation) {
    case 0:
      put32(bytes, site, UINT32_MAX);
      break;
    case 1:
      put32(bytes, site + 4, UINT32_MAX);
      break;
    case 2:
      put32(bytes, site + 12, 1);
      break;
    case 3:
      put32(bytes, site + 24, UINT32_MAX);
      break;
    case 4:
      put32(bytes, site + 28, 1);
      break;
    case 5:
      put32(bytes, site + 32, 1);
      break;
    case 6:
      put32(bytes, site + 24 + 3 * 16 + 12, 0);
      break;
    }
    put64(bytes, 32, imageChecksum(bytes));
    fixture.execution.bytecode = bytes.data();
    fixture.execution.bytecode_size = bytes.size();
    fixture.execution.checksum = imageChecksum(bytes);
    uint64_t scratchSize = 0, scratchAlignment = 0;
    EXPECT_EQ(talos_rt_validate_design_bytecode(
                  fixture.entry, nullptr, &scratchSize, &scratchAlignment),
              TALOS_RT_INVALID_BYTECODE);
  }
}

TEST(DesignBytecode, StepLimitCountsEachInstructionOnceOnEitherPath) {
  // Two-tier B3: consecutive fast-path instructions run in one tight loop and
  // an instruction the fast path declines runs on the general path; a step
  // limit still counts every instruction exactly once.
  std::vector<uint8_t> bytecode = makeMixedPathBytecode();
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             1,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  for (uint64_t limit = 1; limit <= 5; ++limit) {
    SCOPED_TRACE(limit);
    std::array<uint64_t, 6> frame{};
    talos_rt_fragment_action_v1 action{};
    talos_rt_status status = talos_rt_execute_design_bytecode(
        entry, context, frame.data(), sizeof(frame), 0, sizeof(frame), 0, limit,
        &action);
    if (limit < 4) {
      EXPECT_EQ(status, TALOS_RT_STEP_LIMIT);
      continue;
    }
    ASSERT_EQ(status, TALOS_RT_OK);
    EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
    EXPECT_EQ(frame[0] & 0xffffffffu, 0x12345678u);
    EXPECT_EQ(frame[2], UINT64_C(0xfedcba9876543210));
  }
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, WideConstantsAndFrameTransfersMatchTheGeneralPath) {
  // Two-tier B3: the context's own image runs wide constants and canonical
  // frame transfers as byte-copy fast ops; a copy of the image (another
  // descriptor) runs the general implementation. Both leave the same frame,
  // and a canonical frame too small for a transfer fails the same way.
  std::vector<uint8_t> bytecode = makeWideTransferBytecode();
  std::vector<uint8_t> copy = bytecode;
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             1,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_execution_descriptor_v1 other = execution;
  other.bytecode = copy.data();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  // 120 canonical bytes, then 224 scratch bytes.
  using Frame = std::array<uint64_t, 43>;
  auto run = [&](const talos_rt_execution_descriptor_v1 &descriptor,
                 uint64_t canonicalSize, Frame &frame) {
    frame.fill(UINT64_C(0xaaaaaaaaaaaaaaaa));
    talos_rt_fragment_action_v1 action{};
    talos_rt_design_bytecode_entry_v1 entry{&descriptor, 0, 0};
    uint8_t *base =
        reinterpret_cast<uint8_t *>(frame.data()) + 120 - canonicalSize;
    return talos_rt_execute_design_bytecode(entry, context, base,
                                            canonicalSize + 224, canonicalSize,
                                            224, 0, 0, &action);
  };
  Frame fast{}, general{};
  ASSERT_EQ(run(execution, 120, fast), TALOS_RT_OK);
  ASSERT_EQ(run(other, 120, general), TALOS_RT_OK);
  EXPECT_EQ(fast, general);
  // Canonical frame: the 65-bit planes at 0 and 16, the 384 bits at 32.
  EXPECT_EQ(fast[0], UINT64_C(0xfedcba9876543210));
  EXPECT_EQ(fast[1], 1u);
  EXPECT_EQ(fast[2], 0xf0u);
  EXPECT_EQ(fast[3], 1u);
  for (size_t limb = 0; limb != 6; ++limb)
    EXPECT_EQ(fast[4 + limb], UINT64_C(0x0101010101010101) * (limb + 1));
  // The 20-byte transfer: 10 bytes per plane at 80 and 104.
  EXPECT_EQ(fast[10], UINT64_C(0xfedcba9876543210));
  EXPECT_EQ(fast[11] & 0xffff, 1u);
  EXPECT_EQ(fast[13], 0xf0u);
  EXPECT_EQ(fast[14] & 0xffff, 1u);
  // Scratch starts at word 15: r2 (word 25) reloaded the 65-bit value; r3
  // (word 29) reloaded 40 bytes and zeroed the rest of its 48.
  for (size_t word = 0; word != 4; ++word)
    EXPECT_EQ(fast[25 + word], fast[word]);
  for (size_t limb = 0; limb != 5; ++limb)
    EXPECT_EQ(fast[29 + limb], fast[4 + limb]);
  EXPECT_EQ(fast[34], 0u);
  // r4 (word 35) is masked to 65 bits in both planes.
  EXPECT_EQ(fast[35], 7u);
  EXPECT_EQ(fast[36], 1u);
  EXPECT_EQ(fast[37], 9u);
  EXPECT_EQ(fast[38], 0u);
  // r5 (word 39, planes 16 bytes apart) was all ones; the 20-byte load
  // zeroed it and filled 10 bytes of each plane.
  EXPECT_EQ(fast[39], UINT64_C(0xfedcba9876543210));
  EXPECT_EQ(fast[40], 1u);
  EXPECT_EQ(fast[41], 0xf0u);
  EXPECT_EQ(fast[42], 1u);
  // The 384-bit store needs 80 canonical bytes.
  EXPECT_EQ(run(execution, 72, fast), TALOS_RT_INVALID_FRAME);
  EXPECT_EQ(run(other, 72, general), TALOS_RT_INVALID_FRAME);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, BitwiseSelectFollowsTheConditionalOperatorPerBit) {
  // IEEE 1800-2023 11.4.11 per bit. The 64 lanes enumerate every {0, 1, x, z}
  // triple: lane i has condition code i / 16, true code (i / 4) % 4 and false
  // code i % 4 (codes 0, 1, x, z; Z is a one value bit under an unknown bit).
  // A known condition bit takes the operand bit, Z included; an X or Z one
  // keeps a common known 0 or 1 and is X otherwise (Table 11-20). The
  // context's own image runs the fast op, a copy the general path.
  const uint64_t planes[6] = {
      UINT64_C(0xffff0000ffff0000), UINT64_C(0xffffffff00000000),
      UINT64_C(0xf0f0f0f0f0f0f0f0), UINT64_C(0xff00ff00ff00ff00),
      UINT64_C(0xaaaaaaaaaaaaaaaa), UINT64_C(0xcccccccccccccccc)};
  std::vector<uint8_t> bytecode = makeBitwiseSelectBytecode(planes);
  std::vector<uint8_t> copy = bytecode;
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             1,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_execution_descriptor_v1 other = execution;
  other.bytecode = copy.data();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  // 16 canonical bytes, then 64 scratch bytes.
  using Frame = std::array<uint64_t, 10>;
  auto run = [&](const talos_rt_execution_descriptor_v1 &descriptor,
                 Frame &frame) {
    frame.fill(UINT64_C(0xaaaaaaaaaaaaaaaa));
    talos_rt_fragment_action_v1 action{};
    talos_rt_design_bytecode_entry_v1 entry{&descriptor, 0, 0};
    return talos_rt_execute_design_bytecode(
        entry, context, reinterpret_cast<uint8_t *>(frame.data()), 80, 16, 64,
        0, 0, &action);
  };
  Frame fast{}, general{};
  ASSERT_EQ(run(execution, fast), TALOS_RT_OK);
  ASSERT_EQ(run(other, general), TALOS_RT_OK);
  EXPECT_EQ(fast, general);
  EXPECT_EQ(fast[0], UINT64_C(0x00200020f0f0aaaa));
  EXPECT_EQ(fast[1], UINT64_C(0xffdeffdeff00cccc));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, CodeFallingOffAFunctionsEndIsRejected) {
  // Two-tier B3: the fast loop does not check pc. Validation bounds every
  // jump, and a last instruction that can fall through runs in the general
  // loop. Validation skips the initialization analysis (and with it the
  // fall-off check) above 2,000 instructions, so such an instruction must
  // still be rejected after it ran, not read past the plan.
  std::vector<uint8_t> bytecode = makeFallOffBytecode();
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             1,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  for (uint64_t limit : {uint64_t{0}, uint64_t{2001}, uint64_t{2002}}) {
    SCOPED_TRACE(limit);
    std::array<uint64_t, 2> frame{};
    talos_rt_fragment_action_v1 action{};
    EXPECT_EQ(talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                               sizeof(frame), 0, sizeof(frame),
                                               0, limit, &action),
              TALOS_RT_INVALID_BYTECODE);
    EXPECT_EQ(frame[0], 0x12345678u);
  }
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, BlockArgumentCopiesAreParallelOnEitherPath) {
  // Two-tier B3: jumps and branches with block arguments copy through a
  // resolved run on the fast path (the context's image) and through copyMap
  // on the general path (a byte copy of the image): both assign in parallel,
  // and a branch not taken copies nothing.
  std::vector<uint8_t> bytecode = makeBlockCopyBytecode();
  std::vector<uint8_t> copy = bytecode;
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             1,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_execution_descriptor_v1 other = execution;
  other.bytecode = copy.data();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  using Frame = std::array<uint64_t, 46>;
  auto run = [&](const talos_rt_execution_descriptor_v1 &descriptor,
                 Frame &frame) {
    talos_rt_fragment_action_v1 action{};
    talos_rt_design_bytecode_entry_v1 entry{&descriptor, 0, 0};
    talos_rt_status status = talos_rt_execute_design_bytecode(
        entry, context, frame.data(), sizeof(frame), 0, sizeof(frame), 0, 0,
        &action);
    EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
    return status;
  };
  Frame fast{}, general{};
  ASSERT_EQ(run(execution, fast), TALOS_RT_OK);
  ASSERT_EQ(run(other, general), TALOS_RT_OK);
  EXPECT_EQ(fast, general);
  // Swapped by the branch, swapped back by the jump, which also copied the
  // swapped r0 into r4; the X branch then copied r0 into r4.
  EXPECT_EQ(fast[0], 0x11u);
  EXPECT_EQ(fast[2], 0x22u);
  EXPECT_EQ(fast[6], 0x11u);
  // r5 <- r6, r6 <- r7, r7 <- r5.
  for (uint64_t limb = 0; limb != 12; ++limb) {
    EXPECT_EQ(fast[8 + limb], 0x0600 + limb);
    EXPECT_EQ(fast[20 + limb], 0x0700 + limb);
    EXPECT_EQ(fast[32 + limb], 0x0500 + limb);
  }
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ActivationsUseTheContextImageOnlyForItsOwnEntries) {
  // Two-tier B2 Q7: an activation of the context's own execution uses the
  // image validated at context creation without copying or re-checking it;
  // an entry naming a function out of range or a nonzero reserved field is
  // still rejected, and an entry of another execution descriptor is checked
  // and validated on its own.
  std::vector<uint8_t> bytecode = makeSharedSuspendBytecode();
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             1,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  auto run = [&](const talos_rt_design_bytecode_entry_v1 &entry) {
    std::array<uint64_t, 1> frame{};
    talos_rt_fragment_action_v1 action{};
    return talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                            sizeof(frame), 0, 8, 0, 0, &action);
  };
  EXPECT_EQ(run({&execution, 1, 0}), TALOS_RT_OK);
  EXPECT_EQ(run({&execution, 2, 0}), TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(run({&execution, 0, 1}), TALOS_RT_INVALID_BYTECODE);
  talos_rt_execution_descriptor_v1 other = execution;
  EXPECT_EQ(run({&other, 1, 0}), TALOS_RT_OK);
  std::vector<uint8_t> corrupt = bytecode;
  corrupt.back() ^= 1;
  other.bytecode = corrupt.data();
  EXPECT_EQ(run({&other, 1, 0}), TALOS_RT_INVALID_BYTECODE);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, SharedBodiesSuspendAtTheirOwnContinuationIds) {
  // CONTINUE names its continuation the same way.
  for (uint32_t function : {0u, 1u}) {
    std::vector<uint8_t> continued =
        makeSharedSuspendBytecode(TALOS_RT_DB_CONTINUE);
    talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                               TALOS_RT_EXECUTION_HAS_BYTECODE,
                                               0,
                                               continued.data(),
                                               continued.size(),
                                               nullptr,
                                               0,
                                               1,
                                               imageChecksum(continued),
                                               nullptr,
                                               0,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               0};
    talos_rt_design_bytecode_entry_v1 entry{&execution, function, 0};
    talos_rt_context *context = nullptr;
    ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
              TALOS_RT_OK);
    std::array<uint64_t, 1> frame{};
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                               sizeof(frame), 0, 8, 0, 0,
                                               &action),
              TALOS_RT_OK);
    EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_CONTINUE);
    EXPECT_EQ(action.continuation, function ? 9u : 5u);
    talos_rt_v1_context_destroy(context);
  }

  std::vector<uint8_t> bytecode = makeSharedSuspendBytecode();
  for (uint32_t function : {0u, 1u}) {
    SCOPED_TRACE(function);
    uint32_t id = function ? 9 : 5;
    talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                               TALOS_RT_EXECUTION_HAS_BYTECODE,
                                               0,
                                               bytecode.data(),
                                               bytecode.size(),
                                               nullptr,
                                               0,
                                               1,
                                               imageChecksum(bytecode),
                                               nullptr,
                                               0,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               0};
    talos_rt_design_bytecode_entry_v1 entry{&execution, function, 0};
    talos_rt_context *context = nullptr;
    ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
              TALOS_RT_OK);
    std::array<uint64_t, 1> frame{};
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                               sizeof(frame), 0, 8, 0, 0,
                                               &action),
              TALOS_RT_OK);
    EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_SUSPEND);
    EXPECT_EQ(action.suspend_kind, TALOS_RT_SUSPEND_DELAY);
    EXPECT_EQ(action.continuation, id);
    EXPECT_EQ(action.payload, 3u);
    // Resuming at the function's own id enters the shared range at the
    // record's position.
    action = {};
    ASSERT_EQ(talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                               sizeof(frame), 0, 8, id, 0,
                                               &action),
              TALOS_RT_OK);
    EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
    EXPECT_EQ(talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                               sizeof(frame), 0, 8,
                                               function ? 5 : 9, 0, &action),
              TALOS_RT_INVALID_CONTINUATION);
    talos_rt_v1_context_destroy(context);
  }

  // An ordinal past the function's records is rejected.
  std::vector<uint8_t> missing = bytecode;
  size_t suspend = get64(missing, 72) + 32;
  put64(missing, suspend + 24, 2);
  put64(missing, 32, imageChecksum(missing));
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             missing.data(),
                                             missing.size(),
                                             nullptr,
                                             0,
                                             1,
                                             imageChecksum(missing),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  uint64_t scratchSize = 0, scratchAlignment = 0;
  EXPECT_EQ(talos_rt_validate_design_bytecode(entry, nullptr, &scratchSize,
                                              &scratchAlignment),
            TALOS_RT_INVALID_BYTECODE);
}

// Two-tier B4: rewrites a fixed-width test image's code table in the compact
// encoding (u32 offsets, then opcode, field mask and minimal LEB128 fields),
// shifting the later tables and header offsets. `mutate` may edit the
// encoded bytes (offsets included) before the checksum is set.
std::vector<uint8_t> compactCode(
    const std::vector<uint8_t> &fixed,
    const std::function<void(std::vector<uint8_t> &, size_t)> &mutate = {}) {
  size_t codeOffset = get64(fixed, 72);
  size_t count = get64(fixed, 80);
  std::vector<uint8_t> code(count * 4, 0);
  for (size_t index = 0; index != count; ++index) {
    put32(code, index * 4, static_cast<uint32_t>(code.size() - count * 4));
    const uint8_t *record = fixed.data() + codeOffset + index * 32;
    uint64_t fields[7] = {
        get16(fixed, codeOffset + index * 32 + 2), 0, 0, 0, 0, 0, 0};
    for (unsigned field = 1; field != 6; ++field)
      fields[field] = get32(fixed, codeOffset + index * 32 + field * 4);
    fields[6] = get64(fixed, codeOffset + index * 32 + 24);
    code.push_back(record[0]);
    uint8_t mask = 0;
    for (unsigned bit = 0; bit != 7; ++bit)
      if (fields[bit])
        mask |= uint8_t{1} << bit;
    code.push_back(mask);
    for (uint64_t value : fields)
      for (; value; value >>= 7)
        code.push_back((value & 0x7f) | (value > 0x7f ? 0x80 : 0));
  }
  if (mutate)
    mutate(code, count);
  size_t oldEnd = codeOffset + count * 32;
  size_t newEnd = codeOffset + code.size();
  size_t delta = ((newEnd + 7) & ~size_t{7}) - oldEnd;
  std::vector<uint8_t> bytes(fixed.begin(), fixed.begin() + codeOffset);
  bytes.insert(bytes.end(), code.begin(), code.end());
  bytes.resize((newEnd + 7) & ~size_t{7}, 0);
  bytes.insert(bytes.end(), fixed.begin() + oldEnd, fixed.end());
  for (size_t field = 40; field < 216; field += 16)
    if (field != 72 && get64(bytes, field) >= oldEnd)
      put64(bytes, field, get64(bytes, field) + delta);
  put64(bytes, 24, bytes.size());
  put32(bytes, 20, TALOS_RT_DESIGN_BYTECODE_COMPACT_CODE);
  put64(bytes, 216, code.size());
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

talos_rt_status validateStandalone(std::vector<uint8_t> &bytes,
                                   uint32_t function = 0) {
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytes.data(),
                                             bytes.size(),
                                             nullptr,
                                             0,
                                             65,
                                             imageChecksum(bytes),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_design_bytecode_entry_v1 entry{&execution, function, 0};
  uint64_t scratchSize = 0, scratchAlignment = 0;
  return talos_rt_validate_design_bytecode(entry, nullptr, &scratchSize,
                                           &scratchAlignment);
}

// Compact code decodes to the same instructions as the fixed-width table,
// and runs the same; a malformed encoding fails code validation, and a
// malformed table header fails parsing.
// Older read images serialized an explicit application-return fence after
// a publishing operation. Its on-wire opcode stays 69 after the encoder
// stops emitting it. A clear latch falls through, and a latched $finish
// terminates this activation before its next continuation (38.4).
TEST(DesignBytecode, ExecutesLegacyPublicationFence) {
  Fixture fixture;
  const size_t code = get64(fixture.bytecode, 72);
  instruction(fixture.bytecode, code, 1, 69);
  instruction(fixture.bytecode, code, 2, TALOS_RT_DB_CONTINUE);
  fixture.bytecode = compactCode(fixture.bytecode);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  ASSERT_EQ(validateStandalone(fixture.bytecode), TALOS_RT_OK);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  std::array<uint64_t, 8> frame{};
  talos_rt_fragment_action_v1 action{};
  auto execute = [&] {
    return talos_rt_execute_design_bytecode(fixture.entry, context,
                                            frame.data(), sizeof(frame), 32, 32,
                                            0, 0, &action);
  };
  ASSERT_EQ(execute(), TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_CONTINUE);
  ASSERT_EQ(talos_rt_v1_scheduler_finish(context, 0), TALOS_RT_OK);
  ASSERT_EQ(execute(), TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, CompactCodeDecodesLikeFixedCode) {
  for (std::vector<uint8_t> fixed :
       {makeBytecode(), makeSchedulerBytecode(), makeVPIBytecode(),
        makeSharedSuspendBytecode()}) {
    std::vector<uint8_t> compact = compactCode(fixed);
    ASSERT_EQ(validateStandalone(fixed), TALOS_RT_OK);
    ASSERT_EQ(validateStandalone(compact), TALOS_RT_OK);
    using namespace talos::designbytecode;
    talos_rt_execution_descriptor_v1 fixedExecution{}, compactExecution{};
    for (auto [execution, bytes] : {std::pair{&fixedExecution, &fixed},
                                    std::pair{&compactExecution, &compact}}) {
      execution->version = TALOS_RT_VERSION;
      execution->flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
      execution->bytecode = bytes->data();
      execution->bytecode_size = bytes->size();
      execution->state_bit_count = 65;
      execution->checksum = imageChecksum(*bytes);
    }
    Image fixedImage, compactImage;
    ASSERT_TRUE(
        loadValidatedImage({&fixedExecution, 0, 0}, nullptr, fixedImage, true));
    ASSERT_TRUE(loadValidatedImage({&compactExecution, 0, 0}, nullptr,
                                   compactImage, true));
    ASSERT_TRUE(compactImage.compactCode);
    ASSERT_EQ(fixedImage.instructionCount, compactImage.instructionCount);
    for (uint64_t index = 0; index != fixedImage.instructionCount; ++index) {
      Instruction lhs = instructionAt(fixedImage, index);
      Instruction rhs = instructionAt(compactImage, index);
      EXPECT_EQ(
          std::tie(lhs.opcode, lhs.flags, lhs.destination, lhs.source0,
                   lhs.source1, lhs.source2, lhs.auxiliary, lhs.immediate),
          std::tie(rhs.opcode, rhs.flags, rhs.destination, rhs.source0,
                   rhs.source1, rhs.source2, rhs.auxiliary, rhs.immediate))
          << index;
    }
  }

  // The compact suspend image runs: its first function suspends at id 5.
  {
    std::vector<uint8_t> compact = compactCode(makeSharedSuspendBytecode());
    talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                               TALOS_RT_EXECUTION_HAS_BYTECODE,
                                               0,
                                               compact.data(),
                                               compact.size(),
                                               nullptr,
                                               0,
                                               1,
                                               imageChecksum(compact),
                                               nullptr,
                                               0,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               0};
    talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
    talos_rt_context *context = nullptr;
    ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
              TALOS_RT_OK);
    std::array<uint64_t, 1> frame{};
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                               sizeof(frame), 0, 8, 0, 0,
                                               &action),
              TALOS_RT_OK);
    EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_SUSPEND);
    EXPECT_EQ(action.continuation, 5u);
    talos_rt_v1_context_destroy(context);
  }

  // makeBytecode: 0 CONSTANT (flags 0, dst 0, imm 0) is "01 00"; 1
  // STORE_FRAME dst 0 src0 0 src1 0 is "18 00"; 2 TERMINATE is "23 00".
  std::vector<uint8_t> fixed = makeBytecode();
  auto rejected =
      [&](std::function<void(std::vector<uint8_t> &, size_t)> mutate) {
        std::vector<uint8_t> compact = compactCode(fixed, mutate);
        return validateStandalone(compact);
      };
  ASSERT_EQ(rejected({}), TALOS_RT_OK);
  // An empty range (instruction 1 starts where instruction 0 does), a range
  // too short for the opcode and mask, and a range past the byte area.
  for (uint32_t offset : {0u, 1u})
    EXPECT_EQ(rejected([offset](std::vector<uint8_t> &code, size_t) {
                put32(code, 4, offset);
              }),
              TALOS_RT_INVALID_BYTECODE)
        << offset;
  EXPECT_EQ(rejected([](std::vector<uint8_t> &code, size_t) {
              put32(code, 8, 0xffff);
            }),
            TALOS_RT_INVALID_BYTECODE);
  // A reserved mask bit.
  EXPECT_EQ(rejected([](std::vector<uint8_t> &code, size_t count) {
              code[count * 4 + 1] = 0x80;
            }),
            TALOS_RT_INVALID_BYTECODE);
  // A present field that is zero, then an overlong (non-minimal) field.
  EXPECT_EQ(rejected([](std::vector<uint8_t> &code, size_t count) {
              code[count * 4 + 1] = 0x02;
              code.insert(code.begin() + count * 4 + 2, 0x00);
              for (size_t index = 1; index != count; ++index)
                put32(code, index * 4, get32(code, index * 4) + 1);
            }),
            TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(rejected([](std::vector<uint8_t> &code, size_t count) {
              code[count * 4 + 1] = 0x02;
              code.insert(code.begin() + count * 4 + 2, {0x81, 0x00});
              for (size_t index = 1; index != count; ++index)
                put32(code, index * 4, get32(code, index * 4) + 2);
            }),
            TALOS_RT_INVALID_BYTECODE);
  // The last instruction (TERMINATE, "23 00") with a truncated field, a
  // field longer than 10 bytes, bits past 64 in the 10th byte, and a 32-bit
  // field of 2^32.
  auto lastFields = [&](std::vector<uint8_t> fields) {
    return rejected([fields](std::vector<uint8_t> &code, size_t count) {
      size_t last = count * 4 + get32(code, (count - 1) * 4);
      code.resize(last + 1);
      code.insert(code.end(), fields.begin(), fields.end());
    });
  };
  EXPECT_EQ(lastFields({0x02, 0x80}), TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(lastFields({0x40, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                        0x80, 0x80, 0x01}),
            TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(lastFields({0x40, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                        0xff, 0x02}),
            TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(lastFields({0x02, 0x80, 0x80, 0x80, 0x80, 0x10}),
            TALOS_RT_INVALID_BYTECODE);
  // A 10-byte immediate of UINT64_MAX is valid (TERMINATE ignores it) and
  // decodes exactly.
  {
    std::vector<uint8_t> wide =
        compactCode(fixed, [](std::vector<uint8_t> &code, size_t count) {
          size_t last = count * 4 + get32(code, (count - 1) * 4);
          code.resize(last + 1);
          code.insert(code.end(), {0x40, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                   0xff, 0xff, 0xff, 0x01});
        });
    ASSERT_EQ(validateStandalone(wide), TALOS_RT_OK);
    talos_rt_execution_descriptor_v1 execution{};
    execution.version = TALOS_RT_VERSION;
    execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
    execution.bytecode = wide.data();
    execution.bytecode_size = wide.size();
    execution.state_bit_count = 65;
    execution.checksum = imageChecksum(wide);
    talos::designbytecode::Image image;
    ASSERT_TRUE(talos::designbytecode::loadValidatedImage(
        {&execution, 0, 0}, nullptr, image, true));
    EXPECT_EQ(talos::designbytecode::instructionAt(image, 2).immediate,
              UINT64_MAX);
  }
  // Bytes left over after the last instruction's fields.
  EXPECT_EQ(
      rejected([](std::vector<uint8_t> &code, size_t) { code.push_back(0); }),
      TALOS_RT_INVALID_BYTECODE);
  // Flags wider than 16 bits.
  EXPECT_EQ(rejected([](std::vector<uint8_t> &code, size_t count) {
              code[count * 4 + 1] = 0x01;
              code.insert(code.begin() + count * 4 + 2, {0x80, 0x80, 0x04});
              for (size_t index = 1; index != count; ++index)
                put32(code, index * 4, get32(code, index * 4) + 3);
            }),
            TALOS_RT_INVALID_BYTECODE);
  // Header: unused bytes before the first instruction, a code size smaller
  // than the offset table, a code size that disagrees with the tables, an
  // unknown flag, and a code size on fixed-width code.
  EXPECT_EQ(rejected([](std::vector<uint8_t> &code, size_t count) {
              code.insert(code.begin() + count * 4, 4, 0);
              for (size_t index = 0; index != count; ++index)
                put32(code, index * 4, get32(code, index * 4) + 4);
            }),
            TALOS_RT_INVALID_BYTECODE);
  std::vector<uint8_t> small = compactCode(fixed);
  put64(small, 216, 4);
  put64(small, 32, imageChecksum(small));
  EXPECT_EQ(validateStandalone(small), TALOS_RT_INVALID_BYTECODE);
  std::vector<uint8_t> size = compactCode(fixed);
  put64(size, 216, get64(size, 216) + 8);
  put64(size, 32, imageChecksum(size));
  EXPECT_EQ(validateStandalone(size), TALOS_RT_INVALID_BYTECODE);
  std::vector<uint8_t> flag = compactCode(fixed);
  put32(flag, 20, TALOS_RT_DESIGN_BYTECODE_COMPACT_CODE | 2);
  put64(flag, 32, imageChecksum(flag));
  EXPECT_EQ(validateStandalone(flag), TALOS_RT_INVALID_BYTECODE);
  std::vector<uint8_t> fixedSize = fixed;
  put64(fixedSize, 216, 8);
  put64(fixedSize, 32, imageChecksum(fixedSize));
  EXPECT_EQ(validateStandalone(fixedSize), TALOS_RT_INVALID_BYTECODE);

  // A context validates code lazily: it accepts a compact image whose
  // instruction 1 is malformed and rejects the function on first execution.
  std::vector<uint8_t> lazy =
      compactCode(fixed, [](std::vector<uint8_t> &code, size_t count) {
        code[count * 4 + get32(code, 4) + 1] |= 0x80;
      });
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             lazy.data(),
                                             lazy.size(),
                                             nullptr,
                                             0,
                                             65,
                                             imageChecksum(lazy),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  std::array<uint64_t, 4> frame{};
  talos_rt_fragment_action_v1 action{};
  EXPECT_EQ(talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                             sizeof(frame), 0, 32, 0, 0,
                                             &action),
            TALOS_RT_INVALID_BYTECODE);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, MetadataOnlyImageHasNoExecutableEntry) {
  std::vector<uint8_t> bytes(TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, bytes.size());
  put64(bytes, 24, bytes.size());
  for (size_t offset = 40; offset < 216; offset += 16)
    put64(bytes, offset, bytes.size());
  put64(bytes, 32, imageChecksum(bytes));
  talos_rt_execution_descriptor_v1 execution{};
  execution.version = TALOS_RT_VERSION;
  execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
  execution.bytecode = bytes.data();
  execution.bytecode_size = bytes.size();
  execution.checksum = imageChecksum(bytes);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  uint64_t scratchSize = 0, scratchAlignment = 0;
  EXPECT_EQ(talos_rt_validate_design_bytecode(entry, context, &scratchSize,
                                              &scratchAlignment),
            TALOS_RT_INVALID_BYTECODE);
  talos_rt_v1_context_destroy(context);
  execution.flags |= TALOS_RT_EXECUTION_REQUIRE_BYTECODE;
  context = nullptr;
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(context, nullptr);
}

// The image checksum is a serialization contract between the compiler and
// the runtime: pin its values, its excluded 8-byte field (also unaligned or
// running past the end) and its trailing partial word.
TEST(StableHash, ImageChecksumExcludesItsFieldAndHashesTheTail) {
  std::vector<uint8_t> data(43);
  for (size_t index = 0; index != data.size(); ++index)
    data[index] = static_cast<uint8_t>(index * 7 + 1);
  auto hash = [&](const std::vector<uint8_t> &bytes, size_t offset) {
    return talos_stable_image_checksum(bytes.data(), bytes.size(), offset);
  };
  EXPECT_EQ(hash(data, 32), UINT64_C(0x4bd26bd406ae7da3));
  EXPECT_EQ(hash(data, 5), UINT64_C(0x56ffa3f553da2aba));
  EXPECT_EQ(hash(data, 38), UINT64_C(0x44506bdbcb50466a));
  for (size_t offset : {size_t{32}, size_t{5}, size_t{38}}) {
    uint64_t expected = hash(data, offset);
    for (size_t index = 0; index != data.size(); ++index) {
      std::vector<uint8_t> mutated = data;
      mutated[index] ^= 0x80;
      bool excluded = index >= offset && index - offset < 8;
      EXPECT_EQ(hash(mutated, offset) == expected, excluded)
          << offset << ' ' << index;
    }
  }
}

// A context validates the image's tables, function metadata, layouts and
// continuations when it is created, and each function's instructions only
// when that function first executes, so retained bodies that never run cost
// no startup work. A standalone entry still validates every function before
// use. The corrupt function is rejected before any of its instructions run.
TEST(DesignBytecode, ContextValidatesFunctionCodeOnFirstExecution) {
  Fixture fixture;
  constexpr size_t codeOffset =
      TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE + 96 + layoutTableSize(1);
  put16(fixture.bytecode,
        codeOffset + 2 * TALOS_RT_DESIGN_BYTECODE_INSTRUCTION_SIZE, 0xffff);
  put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  uint64_t scratchSize = 0;
  uint64_t scratchAlignment = 0;
  EXPECT_EQ(talos_rt_validate_design_bytecode(fixture.entry, nullptr,
                                              &scratchSize, &scratchAlignment),
            TALOS_RT_INVALID_BYTECODE);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create_for_context(
                context, &fixture.descriptor, &instance),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);

  for (int attempt = 0; attempt != 2; ++attempt) {
    std::array<uint64_t, 8> frame;
    frame.fill(UINT64_C(0x5a5a5a5a5a5a5a5a));
    talos_rt_fragment_action_v1 action{};
    EXPECT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                               frame.data(), sizeof(frame), 32,
                                               32, 0, 0, &action),
              TALOS_RT_INVALID_BYTECODE)
        << attempt;
    // The canonical frame (below the scratch offset) is untouched: no
    // instruction ran. The interpreter clears the scratch before entry.
    for (size_t word = 0; word != 4; ++word)
      EXPECT_EQ(frame[word], UINT64_C(0x5a5a5a5a5a5a5a5a)) << attempt;
  }
  talos_rt_v1_context_destroy(context);

  // The unmodified image creates a context and runs its function.
  Fixture valid;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&valid.execution, &context),
            TALOS_RT_OK);
  std::array<uint64_t, 8> frame{};
  talos_rt_fragment_action_v1 action{};
  EXPECT_EQ(talos_rt_execute_design_bytecode(valid.entry, context, frame.data(),
                                             sizeof(frame), 32, 32, 0, 0,
                                             &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  EXPECT_EQ(frame[0], UINT64_C(0xfedcba9876543210));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ContextBoundProcessCreationReusesValidatedDesign) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);

  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create_for_context(
                context, &fixture.descriptor, &instance),
            TALOS_RT_OK);
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);

  Fixture otherDesign;
  instance = reinterpret_cast<talos_rt_process_instance_v1 *>(uintptr_t{1});
  EXPECT_EQ(talos_rt_v1_process_instance_create_for_context(
                context, &otherDesign.descriptor, &instance),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(instance, nullptr);

  fixture.entry.reserved = 1;
  instance = reinterpret_cast<talos_rt_process_instance_v1 *>(uintptr_t{1});
  EXPECT_EQ(talos_rt_v1_process_instance_create_for_context(
                context, &fixture.descriptor, &instance),
            TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(instance, nullptr);
  fixture.entry.reserved = 0;

  fixture.entry.function = 1;
  instance = reinterpret_cast<talos_rt_process_instance_v1 *>(uintptr_t{1});
  EXPECT_EQ(talos_rt_v1_process_instance_create_for_context(
                context, &fixture.descriptor, &instance),
            TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(instance, nullptr);
  fixture.entry.function = 0;

  instance = reinterpret_cast<talos_rt_process_instance_v1 *>(uintptr_t{1});
  EXPECT_EQ(talos_rt_v1_process_instance_create_for_context(
                nullptr, &fixture.descriptor, &instance),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(instance, nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, FailInstructionAcceptsFatalStatus) {
  Fixture fixture;
  const size_t codeOffset = get64(fixture.bytecode, 72);
  const size_t constantOffset = get64(fixture.bytecode, 104);
  const size_t shape = shapeAt(fixture.bytecode, 0);
  fixture.bytecode[shape] = TALOS_RT_DBREG_STATUS;
  put32(fixture.bytecode, shape + 4, 64);
  put64(fixture.bytecode, shape + 8, 8);
  instruction(fixture.bytecode, codeOffset, 1, TALOS_RT_DB_FAIL, 0, 0, 0);
  put64(fixture.bytecode, constantOffset, TALOS_RT_FATAL);
  put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  EXPECT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_FATAL);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

uint32_t designWriteObserverCalls = 0;
uint32_t designWriteDirectExecutions = 0;

talos_rt_status designWriteObserverEvaluator(talos_rt_context *,
                                             const uint64_t *, uint32_t,
                                             uint64_t *value, uint64_t *unknown,
                                             uint32_t limbs) {
  if (!value || !unknown || limbs != 1)
    return TALOS_RT_INVALID_ARGUMENT;
  ++designWriteObserverCalls;
  value[0] = 1;
  unknown[0] = 0;
  return TALOS_RT_OK;
}

talos_rt_status designWriteWaitRequirements(uint64_t *size,
                                            uint64_t *alignment) {
  if (!size || !alignment)
    return TALOS_RT_INVALID_ARGUMENT;
  *size = 0;
  *alignment = 1;
  return TALOS_RT_OK;
}

talos_rt_status designWriteWaitExecute(talos_rt_process_instance_v1 *instance) {
  if (!instance || !instance->action)
    return TALOS_RT_INVALID_ARGUMENT;
  *instance->action = {TALOS_RT_FRAGMENT_SUSPEND,
                       TALOS_RT_SUSPEND_OBSERVER,
                       1,
                       TALOS_RT_ACTION_FRAME_WAIT_RECORD,
                       0,
                       176};
  return TALOS_RT_OK;
}

void designWriteWaitDestroy(talos_rt_process_instance_v1 *) {}

talos_rt_status
designWriteDirectExecute(talos_rt_process_instance_v1 *instance) {
  if (!instance || !instance->action)
    return TALOS_RT_INVALID_ARGUMENT;
  ++designWriteDirectExecutions;
  if (instance->continuation == 0) {
    *instance->action = {TALOS_RT_FRAGMENT_SUSPEND,
                         TALOS_RT_SUSPEND_CHANGE,
                         1,
                         TALOS_RT_ACTION_FRAME_WAIT_RECORD,
                         0,
                         48};
  } else {
    *instance->action = {
        TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
  }
  return TALOS_RT_OK;
}

void populateDesignWriteWait(void *frame) {
  std::memset(frame, 0, 176);
  auto *wait = static_cast<talos_rt_computed_wait_record_v1 *>(frame);
  *wait = {TALOS_RT_VERSION,
           TALOS_RT_SUSPEND_OBSERVER,
           TALOS_RT_COMPUTED_WAIT_INTERLEAVED,
           1,
           1,
           0,
           1,
           1,
           96,
           128,
           128,
           144,
           160,
           0,
           176,
           0};
  auto *binding = reinterpret_cast<talos_rt_computed_observer_v1 *>(
      static_cast<uint8_t *>(frame) + wait->observers_offset);
  *binding = {7, 0, 0, 0, 1, 160, 0};
  auto *dependency = reinterpret_cast<talos_rt_computed_dependency_v1 *>(
      static_cast<uint8_t *>(frame) + wait->dependencies_offset);
  *dependency = {0, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL, 65};
  auto *clause = reinterpret_cast<talos_rt_computed_clause_v1 *>(
      static_cast<uint8_t *>(frame) + wait->clauses_offset);
  *clause = {0, TALOS_RT_OBSERVER_CONDITION_NONE, TALOS_RT_WAIT_EDGE_CHANGE, 0};
}

TEST(DesignBytecode, RejectsMalformedActivationBytecodeInventory) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  talos_rt_activation_descriptor_v1 activation{
      1, nullptr, 99, TALOS_RT_ACTIVATION_HAS_BYTECODE};
  fixture.execution.activations = &activation;
  fixture.execution.activation_count = 1;

#ifdef TALOS_RT_BYTECODE_VALIDATION_DIAGNOSTICS
  testing::internal::CaptureStderr();
#endif
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);
#ifdef TALOS_RT_BYTECODE_VALIDATION_DIAGNOSTICS
  EXPECT_NE(testing::internal::GetCapturedStderr().find(
                "activation bytecode function is out of range"),
            std::string::npos);
#endif
  EXPECT_EQ(context, nullptr);

  activation.bytecode_function = 0;
  activation.code_unit_id = 2;
#ifdef TALOS_RT_BYTECODE_VALIDATION_DIAGNOSTICS
  testing::internal::CaptureStderr();
#endif
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);
#ifdef TALOS_RT_BYTECODE_VALIDATION_DIAGNOSTICS
  EXPECT_NE(testing::internal::GetCapturedStderr().find(
                "activation descriptor does not match bytecode function"),
            std::string::npos);
#endif
  EXPECT_EQ(context, nullptr);
}

TEST(DesignBytecode, ReportsMalformedImageReason) {
  Fixture fixture;
  fixture.bytecode[0] ^= 1;

#ifdef TALOS_RT_BYTECODE_VALIDATION_DIAGNOSTICS
  testing::internal::CaptureStderr();
#endif
  talos_rt_context *context = nullptr;
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);
#ifdef TALOS_RT_BYTECODE_VALIDATION_DIAGNOSTICS
  const std::string diagnostic = testing::internal::GetCapturedStderr();
  EXPECT_NE(diagnostic.find("invalid bytecode header identity, size, or "
                            "checksum"),
            std::string::npos);
  EXPECT_NE(diagnostic.find("DesignBytecodeImage.cpp:"), std::string::npos);
#endif
  EXPECT_EQ(context, nullptr);
}

TEST(DesignBytecode, DesignWritePublishesToComputedObservers) {
  Fixture fixture;
  talos_rt_observer_descriptor_v1 observer{7,
                                           nullptr,
                                           0,
                                           1,
                                           0,
                                           TALOS_RT_OBSERVER_NO_BYTECODE,
                                           designWriteObserverEvaluator,
                                           0};
  fixture.execution.observers = &observer;
  fixture.execution.observer_count = 1;

  talos_rt_frame_field_v1 field{
      TALOS_RT_FRAME_WAIT, TALOS_RT_FRAME_FIELD_FLAGS_NONE, 0, 176, 8, 0};
  std::array<uint32_t, 2> continuations{{0, 1}};
  talos_rt_frame_layout_v1 layout{TALOS_RT_VERSION,
                                  0,
                                  176,
                                  8,
                                  &field,
                                  1,
                                  static_cast<uint32_t>(continuations.size()),
                                  continuations.data(),
                                  0};
  layout.checksum = frameChecksum(layout);
  talos_rt_process_descriptor_v1 process{{TALOS_RT_DESCRIPTOR_PROCESS, 0, 83},
                                         TALOS_RT_VERSION,
                                         0,
                                         TALOS_RT_TIER_MASK_NATIVE,
                                         0,
                                         &layout,
                                         designWriteWaitRequirements,
                                         designWriteWaitExecute,
                                         designWriteWaitDestroy,
                                         nullptr,
                                         &fixture.execution,
                                         nullptr};

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&process, &instance),
            TALOS_RT_OK);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
            TALOS_RT_OK);
  ASSERT_EQ(frameSize, 176u);
  populateDesignWriteWait(frame);
  ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);

  static constexpr std::string_view name = "top.value";
  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(
      talos_rt_v1_design_lookup(&fixture.execution,
                                reinterpret_cast<const uint8_t *>(name.data()),
                                name.size(), &cursor),
      TALOS_RT_OK);
  std::array<uint64_t, 2> value{{1, 0}};
  std::array<uint64_t, 2> unknown{};
  context->signalValueSnapshots[0] = {1, false, false};
  context->signalValueSnapshots[64] = {1, false, false};
  designWriteObserverCalls = 0;
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, value.data(),
                                     unknown.data(), 65),
            TALOS_RT_OK);
  EXPECT_EQ(designWriteObserverCalls, 1u);
  EXPECT_TRUE(context->signalValueSnapshots.empty());
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, DesignWritePublishesCanonicalStaticSignalIdentity) {
  Fixture fixture;
  talos_rt_frame_field_v1 field{
      TALOS_RT_FRAME_WAIT, TALOS_RT_FRAME_FIELD_FLAGS_NONE, 0, 48, 8, 0};
  std::array<uint32_t, 2> continuations{{0, 1}};
  talos_rt_frame_layout_v1 layout{TALOS_RT_VERSION,
                                  0,
                                  48,
                                  8,
                                  &field,
                                  1,
                                  static_cast<uint32_t>(continuations.size()),
                                  continuations.data(),
                                  0};
  layout.checksum = frameChecksum(layout);
  talos_rt_process_descriptor_v1 process{{TALOS_RT_DESCRIPTOR_PROCESS, 0, 84},
                                         TALOS_RT_VERSION,
                                         0,
                                         TALOS_RT_TIER_MASK_NATIVE,
                                         0,
                                         &layout,
                                         designWriteWaitRequirements,
                                         designWriteDirectExecute,
                                         designWriteWaitDestroy,
                                         nullptr,
                                         &fixture.execution,
                                         nullptr};

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 65),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&process, &instance),
            TALOS_RT_OK);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
            TALOS_RT_OK);
  ASSERT_EQ(frameSize, 48u);
  auto *wait = static_cast<talos_rt_wait_record_v1 *>(frame);
  auto *entry = reinterpret_cast<talos_rt_wait_entry_v1 *>(wait + 1);
  *wait = {TALOS_RT_VERSION, TALOS_RT_SUSPEND_CHANGE, 0, 1, 0, 0};
  *entry = {talos_rt_v1_native_state_static_handle(1),
            TALOS_RT_WAIT_EDGE_CHANGE, 65};
  designWriteDirectExecutions = 0;
  ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  ASSERT_EQ(designWriteDirectExecutions, 1u);

  static constexpr std::string_view name = "top.value";
  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(
      talos_rt_v1_design_lookup(&fixture.execution,
                                reinterpret_cast<const uint8_t *>(name.data()),
                                name.size(), &cursor),
      TALOS_RT_OK);
  std::array<uint64_t, 2> value{{1, 0}};
  std::array<uint64_t, 2> unknown{};
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, value.data(),
                                     unknown.data(), 65),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(designWriteDirectExecutions, 2u);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, RejectsNonPackedObserverResultLayout) {
  auto create = [](std::vector<uint8_t> &bytecode,
                   talos_rt_observer_descriptor_v1 &observer,
                   talos_rt_execution_descriptor_v1 &execution,
                   uint8_t resultKind, talos_rt_context **context) {
    bytecode = makeObserverBytecode(resultKind);
    observer = {7, nullptr, 0, 256, 0, 0, nullptr, 0};
    execution = {};
    execution.version = TALOS_RT_VERSION;
    execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
    execution.bytecode = bytecode.data();
    execution.bytecode_size = bytecode.size();
    execution.checksum = imageChecksum(bytecode);
    execution.observers = &observer;
    execution.observer_count = 1;
    return talos_rt_v1_context_create_for_design(&execution, context);
  };

  std::vector<uint8_t> bytecode;
  talos_rt_observer_descriptor_v1 observer{};
  talos_rt_execution_descriptor_v1 execution{};
  talos_rt_context *context = nullptr;
  ASSERT_EQ(
      create(bytecode, observer, execution, TALOS_RT_DBREG_BITS, &context),
      TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);

  context = nullptr;
  EXPECT_EQ(
      create(bytecode, observer, execution, TALOS_RT_DBREG_HANDLE, &context),
      TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(context, nullptr);
}

TEST(DesignBytecode, BytecodeComputedObserverWakesOnlyForAffectedSignal) {
  constexpr uint64_t taskID = 17;
  constexpr uint32_t resultWidth = 256;
  constexpr uint32_t dependencyWidth = 65;
  constexpr uint32_t previousLimbCount = resultWidth / 64;
  constexpr uint64_t observersOffset = sizeof(talos_rt_computed_wait_record_v1);
  constexpr uint64_t capturesOffset =
      observersOffset + sizeof(talos_rt_computed_observer_v1);
  constexpr uint64_t dependenciesOffset = capturesOffset;
  constexpr uint64_t clausesOffset =
      dependenciesOffset + sizeof(talos_rt_computed_dependency_v1);
  constexpr uint64_t previousOffset =
      clausesOffset + sizeof(talos_rt_computed_clause_v1);
  constexpr uint64_t waitSize =
      previousOffset + 2 * previousLimbCount * sizeof(uint64_t);

  Fixture fixture;
  fixture.bytecode = makeObserverBytecode(TALOS_RT_DBREG_BITS);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_observer_descriptor_v1 observer{7, nullptr, 0,       resultWidth,
                                           0, 0,       nullptr, 0};
  fixture.execution.observers = &observer;
  fixture.execution.observer_count = 1;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);

  ScheduledDesignTask task;
  task.id = taskID;
  task.started = true;
  task.suspendKind = TALOS_RT_SUSPEND_OBSERVER;
  task.waitSize = waitSize;
  task.scratchOffset = waitSize;
  task.frame.resize(waitSize);

  auto *wait =
      reinterpret_cast<talos_rt_computed_wait_record_v1 *>(task.frame.data());
  *wait = {TALOS_RT_VERSION,
           TALOS_RT_SUSPEND_OBSERVER,
           TALOS_RT_COMPUTED_WAIT_INTERLEAVED,
           1,
           1,
           0,
           1,
           previousLimbCount,
           observersOffset,
           capturesOffset,
           dependenciesOffset,
           clausesOffset,
           previousOffset,
           0,
           waitSize,
           0};
  auto *binding = reinterpret_cast<talos_rt_computed_observer_v1 *>(
      task.frame.data() + wait->observers_offset);
  *binding = {7, 0, 0, 0, 1, static_cast<uint32_t>(wait->previous_value_offset),
              0};
  auto *dependency = reinterpret_cast<talos_rt_computed_dependency_v1 *>(
      task.frame.data() + wait->dependencies_offset);
  *dependency = {0, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL, dependencyWidth};
  auto *clause = reinterpret_cast<talos_rt_computed_clause_v1 *>(
      task.frame.data() + wait->clauses_offset);
  *clause = {0, TALOS_RT_OBSERVER_CONDITION_NONE, TALOS_RT_WAIT_EDGE_CHANGE, 0};
  auto *previous = reinterpret_cast<uint64_t *>(task.frame.data() +
                                                wait->previous_value_offset);
  previous[0] = 1;
  ASSERT_TRUE(talos_rt_validate_computed_wait_record(&fixture.execution, wait,
                                                     waitSize));

  context->scheduledDesignTasks.push_back(std::move(task));
  context->scheduledDesignTaskIndices.emplace(taskID, 0);
  context->pendingDesignComputedWaiters.push_back(taskID);

  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    ASSERT_TRUE(talos_rt_evaluate_design_observers_unlocked(
        context, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL, 128, 1));
    EXPECT_EQ(context->pendingDesignComputedWaiters,
              std::vector<uint64_t>({taskID}));
    EXPECT_FALSE(context->scheduledDesignTasks.front().signalTriggered);

    uint64_t selectionGeneration = context->schedulerSelectionGeneration;
    ASSERT_TRUE(talos_rt_evaluate_design_observers_unlocked(
        context, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL, 0, dependencyWidth));
    EXPECT_TRUE(context->pendingDesignComputedWaiters.empty());
    EXPECT_TRUE(context->scheduledDesignTasks.front().signalTriggered);
    EXPECT_EQ(context->designPollCandidates.count(taskID), 1u);
    EXPECT_NE(context->schedulerSelectionGeneration, selectionGeneration);
  }
  talos_rt_v1_context_destroy(context);
}

uint64_t mixedTierObservedHandle = UINT64_MAX;
uint8_t mixedTierObservedValue = UINT8_MAX;

talos_rt_status mixedTierRequirements(uint64_t *size, uint64_t *alignment) {
  if (!size || !alignment)
    return TALOS_RT_INVALID_ARGUMENT;
  *size = 0;
  *alignment = 1;
  return TALOS_RT_OK;
}

talos_rt_status mixedTierExecute(talos_rt_process_instance_v1 *instance) {
  if (!instance || !instance->context || !instance->action)
    return TALOS_RT_INVALID_ARGUMENT;
  std::array<uint8_t, 9> dummy{}, value{};
  talos_rt_status status = talos_rt_v1_native_state_load_plane(
      instance->context, dummy.data(), 65, mixedTierObservedHandle, 65, 0, 0,
      value.data());
  if (status != TALOS_RT_OK)
    return status;
  mixedTierObservedValue = value[0];
  instance->native_handle = instance;
  *instance->action = {
      TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
  return TALOS_RT_OK;
}

void mixedTierDestroy(talos_rt_process_instance_v1 *instance) {
  instance->native_handle = nullptr;
}

TEST(DesignBytecode, CopiesAndFillsBitRangesLikeSingleBitAccess) {
  using talos::designbytecode::LimbVector;
  // Deterministic xorshift trials of random source, destination and count
  // alignments across one to four limbs, against a one-bit-at-a-time
  // reference.
  uint64_t seed = 0x9e3779b97f4a7c15ull;
  auto next = [&] {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
  };
  for (unsigned trial = 0; trial != 4000; ++trial) {
    size_t fromLimbs = 1 + next() % 4, toLimbs = 1 + next() % 4;
    LimbVector from(fromLimbs), to(toLimbs);
    for (size_t index = 0; index != fromLimbs; ++index)
      from[index] = next();
    for (size_t index = 0; index != toLimbs; ++index)
      to[index] = next();
    uint64_t source = next() % (fromLimbs * 64);
    uint64_t destination = next() % (toLimbs * 64);
    uint64_t count =
        next() %
        (std::min(fromLimbs * 64 - source, toLimbs * 64 - destination) + 1);
    LimbVector expected = to;
    bool enabled = (next() & 1) != 0;
    if (trial % 2) {
      for (uint64_t bit = 0; bit != count; ++bit)
        talos::designbytecode::setBit(
            expected, destination + bit,
            talos::designbytecode::bit(from, source + bit));
      talos::designbytecode::copyBits(to, destination, from, source, count);
    } else {
      for (uint64_t bit = 0; bit != count; ++bit)
        talos::designbytecode::setBit(expected, destination + bit, enabled);
      talos::designbytecode::fillBits(to, destination, count, enabled);
    }
    ASSERT_TRUE(to == expected)
        << "trial " << trial << " source " << source << " destination "
        << destination << " count " << count;
  }
}

TEST(DesignBytecode, ExecutesArbitraryWidthLogicInSharedScratch) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  void *frame = nullptr;
  uint64_t size = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &size),
            TALOS_RT_OK);
  ASSERT_EQ(size, 32u);
  std::array<uint64_t, 4> planes{};
  std::memcpy(planes.data(), frame, sizeof(planes));
  EXPECT_EQ(planes[0], UINT64_C(0xfedcba9876543210));
  EXPECT_EQ(planes[1], 1u);
  EXPECT_EQ(planes[2], UINT64_C(0xf0));
  EXPECT_EQ(planes[3], 1u);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ExecutesRegisteredImportedZeroTimeCall) {
  constexpr std::string_view symbol = "external_logic";
  uint32_t importID = talos_rt_v1_import_id(
      reinterpret_cast<const uint8_t *>(symbol.data()), symbol.size());
  ASSERT_NE(importID, 0u);
  Fixture fixture;
  fixture.bytecode = makeImportBytecode(importID);
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = nullptr;
  fixture.execution.design_database_size = 0;
  fixture.execution.state_bit_count = 8;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  EXPECT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_TIER_UNAVAILABLE);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);

  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ImportObservation observation;
  ASSERT_EQ(talos_rt_v1_context_register_import(context, importID,
                                                importedLogic, &observation),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  EXPECT_EQ(observation.calls, 1u);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
            TALOS_RT_OK);
  ASSERT_EQ(frameSize, 32u);
  const auto *planes = static_cast<const uint64_t *>(frame);
  EXPECT_EQ(planes[0], UINT64_C(0xfedcba987654cdef));
  EXPECT_EQ(planes[1], 1u);
  EXPECT_EQ(planes[2], UINT64_C(0x30));
  EXPECT_EQ(planes[3], 1u);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ExecutesLegacyRandomSolveIntrinsic) {
  Fixture fixture;
  fixture.bytecode = makeRandomSolveBytecode(false, 0, 0);
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = nullptr;
  fixture.execution.design_database_size = 0;
  fixture.execution.state_bit_count = 8;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  void *frame = nullptr;
  uint64_t size = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &size),
            TALOS_RT_OK);
  ASSERT_GE(size, 16u);
  std::array<uint64_t, 2> outputs{};
  std::memcpy(outputs.data(), frame, sizeof(outputs));
  EXPECT_EQ(outputs[0], 0u);
  EXPECT_EQ(outputs[1], 1u);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ExecutesStatefulRandomSolveIntrinsic) {
  talos_rt_random_state_v1 initial;
  talos_rt_v1_random_state_seed(&initial, 17, 9);
  talos_rt_random_state_v1 expected = initial;
  uint64_t expectedX = 0;
  uint64_t expectedY = 0;
  ASSERT_EQ(talos_rt_v1_random_state_bounded(&expected, 2, &expectedX),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_random_state_bounded(&expected, 2, &expectedY),
            TALOS_RT_OK);

  Fixture fixture;
  fixture.bytecode =
      makeRandomSolveBytecode(true, initial.state, initial.increment);
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = nullptr;
  fixture.execution.design_database_size = 0;
  fixture.execution.state_bit_count = 8;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  void *frame = nullptr;
  uint64_t size = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &size),
            TALOS_RT_OK);
  ASSERT_GE(size, 24u);
  std::array<uint64_t, 3> outputs{};
  std::memcpy(outputs.data(), frame, sizeof(outputs));
  EXPECT_EQ(outputs[0], expectedX | (expectedY << 1));
  EXPECT_EQ(outputs[1], 1u);
  EXPECT_EQ(outputs[2], expected.state);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ExecutesWideRandomSolveIntrinsic) {
  Fixture fixture;
  fixture.bytecode = makeRandomSolveWideBytecode();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = nullptr;
  fixture.execution.design_database_size = 0;
  fixture.execution.state_bit_count = 8;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  void *frame = nullptr;
  uint64_t size = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &size),
            TALOS_RT_OK);
  ASSERT_GE(size, 32u);
  std::array<uint64_t, 4> outputs{};
  std::memcpy(outputs.data(), frame, sizeof(outputs));
  EXPECT_EQ(outputs[0], 5u);
  EXPECT_EQ(outputs[1], 1u);
  EXPECT_EQ(outputs[2], 1u);
  EXPECT_EQ(outputs[3], 73u);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ExecutesRandomCycleIntrinsic) {
  constexpr uint64_t key = UINT64_C(0x7b8124c9d6a53e10);
  constexpr uint64_t position = 37;
  constexpr uint64_t width = 11;
  uint64_t expectedPosition = 0;
  uint64_t expectedValue = 0;
  ASSERT_EQ(talos_rt_v1_random_cycle_next(key, position, width,
                                          &expectedPosition, &expectedValue),
            TALOS_RT_OK);

  Fixture fixture;
  fixture.bytecode = makeRandomCycleBytecode(key, position, width);
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = nullptr;
  fixture.execution.design_database_size = 0;
  fixture.execution.state_bit_count = 8;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  void *frame = nullptr;
  uint64_t size = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &size),
            TALOS_RT_OK);
  ASSERT_GE(size, 16u);
  std::array<uint64_t, 2> outputs{};
  std::memcpy(outputs.data(), frame, sizeof(outputs));
  EXPECT_EQ(outputs[0], expectedPosition);
  EXPECT_EQ(outputs[1], expectedValue);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

// Two-tier B1: when the canonical planes are the generated planes, a design
// bytecode activation reports exactly the roots it wrote to the generated
// unknown summary instead of marking every root afterwards.
TEST(DesignBytecode, SharedPlaneActivationMarksOnlyWrittenRoots) {
  Fixture fixture;
  fixture.bytecode = makeSchedulerBytecode();
  {
    constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
    constexpr size_t layoutOffset = functionOffset + 96;
    constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
    // Store 0xa5 with X in bit 2 to state bits [0, 8) immediately.
    instruction(fixture.bytecode, codeOffset, 3, TALOS_RT_DB_STORE_STATE, 0, 0,
                1, 0);
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  }
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  for (bool shared : {true, false}) {
    SCOPED_TRACE(shared ? "shared planes" : "imported planes");
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    alignas(8) std::array<uint64_t, 2> value{}, unknown{};
    auto *v = reinterpret_cast<uint8_t *>(value.data());
    auto *u = reinterpret_cast<uint8_t *>(unknown.data());
    ASSERT_EQ(shared ? talos_rt_v1_native_state_bind_shared(context, v, u, 65)
                     : talos_rt_v1_native_state_sync(context, v, u, 65),
              TALOS_RT_OK);
    // Root 0 is the written bits [0, 8), root 1 the rest of the state.
    const talos_rt_native_unknown_root_v1 roots[] = {{0, 8, 0, 0},
                                                     {8, 57, 0, 0}};
    uint64_t summary = 0;
    ASSERT_EQ(talos_rt_v1_native_state_bind_unknown_summary(
                  context, u, 65, &summary, roots, 2, nullptr, 0),
              TALOS_RT_OK);
    const uint64_t all[] = {0, 0b11};
    ASSERT_EQ(talos_rt_v1_native_state_refresh_unknown_summary(context, all, 1,
                                                               nullptr),
              1u);
    ASSERT_EQ(summary, 0u);
    const uint64_t markedAll = context->nativeUnknownSummary->markedAll;

    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(
        talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);

    EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0xa5));
    EXPECT_EQ(unknown[0] & UINT64_C(0xff), UINT64_C(0x04));
    if (shared) {
      // Only the written root holds new X/Z; nothing marked every root.
      EXPECT_EQ(summary, 0b01u);
      EXPECT_EQ(context->nativeUnknownSummary->markedAll, markedAll);
    } else {
      // Without shared planes the activation still invalidates every root.
      EXPECT_EQ(summary, 0b11u);
      EXPECT_GT(context->nativeUnknownSummary->markedAll, markedAll);
    }
    talos_rt_v1_context_destroy(context);
  }
}

namespace {
uint64_t sharedPlanePromotionInvalidations = 0;
std::vector<std::pair<uint64_t, uint64_t>> sharedPlanePromotionRanges;
void countSharedPlanePromotionInvalidation() {
  ++sharedPlanePromotionInvalidations;
}
void recordSharedPlanePromotionRange(uint64_t offset, uint64_t width) {
  sharedPlanePromotionRanges.emplace_back(offset, width);
}
} // namespace

// Two-tier B1: an AOT node executed in bytecode over shared planes reports
// only its stored range to the plan's promotion certificates and the unknown
// summary; with imported planes it still invalidates every proof.
TEST(DesignBytecode, SharedPlaneAOTNodeInvalidatesOnlyWrittenRanges) {
  Fixture fixture;
  fixture.bytecode = makeSchedulerBytecode();
  {
    constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
    constexpr size_t layoutOffset = functionOffset + 96;
    constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
    instruction(fixture.bytecode, codeOffset, 3, TALOS_RT_DB_STORE_STATE, 0, 0,
                1, 0);
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  }
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  for (bool shared : {true, false}) {
    SCOPED_TRACE(shared ? "shared planes" : "imported planes");
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    alignas(8) std::array<uint64_t, 2> value{}, unknown{};
    auto *v = reinterpret_cast<uint8_t *>(value.data());
    auto *u = reinterpret_cast<uint8_t *>(unknown.data());
    ASSERT_EQ(shared ? talos_rt_v1_native_state_bind_shared(context, v, u, 65)
                     : talos_rt_v1_native_state_sync(context, v, u, 65),
              TALOS_RT_OK);
    const talos_rt_native_unknown_root_v1 roots[] = {{0, 8, 0, 0},
                                                     {8, 57, 0, 0}};
    uint64_t summary = 0;
    ASSERT_EQ(talos_rt_v1_native_state_bind_unknown_summary(
                  context, u, 65, &summary, roots, 2, nullptr, 0),
              TALOS_RT_OK);
    const uint64_t all[] = {0, 0b11};
    ASSERT_EQ(talos_rt_v1_native_state_refresh_unknown_summary(context, all, 1,
                                                               nullptr),
              1u);

    talos_rt_process_instance_v1 *actor = nullptr;
    talos_rt_native_schedule_plan plan{};
    plan.size = sizeof(plan);
    plan.graph_layout_checksum = fixture.execution.checksum;
    plan.flags = TALOS_RT_NATIVE_SCHEDULE_FULLY_STATIC;
    plan.mutable_state = &actor;
    plan.mutable_state_size = sizeof(actor);
    plan.actor_capacity = 1;
    plan.bind = [](void *state, talos_rt_context *, uint32_t slot,
                   talos_rt_process_instance_v1 *instance) {
      if (slot != 0)
        return TALOS_RT_INVALID_ARGUMENT;
      *static_cast<talos_rt_process_instance_v1 **>(state) = instance;
      return TALOS_RT_OK;
    };
    plan.run = [](void *, talos_rt_context *ctx) {
      constexpr talos_rt_native_schedule_node nodes[] = {{0, 0, UINT32_MAX}};
      return talos_rt_v1_scheduler_run_aot_nodes(ctx, nodes, std::size(nodes));
    };
    plan.fallback_snapshot = [](void *, talos_rt_context *ctx,
                                talos_rt_aot_deopt_snapshot *snapshot) {
      return talos_rt_v1_scheduler_snapshot_aot(ctx, snapshot);
    };
    plan.state_value = v;
    plan.state_unknown = u;
    plan.state_bit_count = 65;
    plan.promotion_invalidate = countSharedPlanePromotionInvalidation;
    plan.promotion_invalidate_range = recordSharedPlanePromotionRange;
    plan.promotion_recheck_range = recordSharedPlanePromotionRange;
    ASSERT_EQ(talos_rt_v1_scheduler_install_aot(context, &plan), TALOS_RT_OK);
    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(
        talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_scheduler_add_aot(context, instance, 0, 0, 0, nullptr,
                                            nullptr, 0, nullptr, 0),
              TALOS_RT_OK);
    const uint64_t markedAll = context->nativeUnknownSummary->markedAll;
    sharedPlanePromotionInvalidations = 0;
    sharedPlanePromotionRanges.clear();
    ASSERT_EQ(talos_rt_v1_scheduler_run_aot(context), TALOS_RT_OK);

    EXPECT_EQ(context->signalDiagnostics.aotNodeExecutions, 1u);
    EXPECT_FALSE(context->nativeScheduleDeoptimized);
    EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0xa5));
    EXPECT_EQ(unknown[0] & UINT64_C(0xff), UINT64_C(0x04));
    if (shared) {
      EXPECT_EQ(sharedPlanePromotionInvalidations, 0u);
      ASSERT_FALSE(sharedPlanePromotionRanges.empty());
      for (auto [offset, width] : sharedPlanePromotionRanges)
        EXPECT_LE(offset + width, 8u);
      EXPECT_EQ(summary, 0b01u);
      EXPECT_EQ(context->nativeUnknownSummary->markedAll, markedAll);
    } else {
      EXPECT_GE(sharedPlanePromotionInvalidations, 1u);
      EXPECT_GT(context->nativeUnknownSummary->markedAll, markedAll);
    }
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, DynamicOverrideRequiresInitializedOwner) {
  auto bytes = makeSchedulerBytecode();
  constexpr size_t code =
      TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE + 96 + layoutTableSize(4);
  // The first two instructions define the value and target. Register 2
  // holds the 64-bit owner. Check both claim and reevaluation.
  for (bool claim : {false, true}) {
    auto flags =
        TALOS_RT_DB_OVERRIDE_DYNAMIC | (claim ? TALOS_RT_DB_OVERRIDE_CLAIM : 0);
    for (bool initialized : {true, false}) {
      instruction(bytes, code, initialized ? 2 : 3, TALOS_RT_DB_CONSTANT, 0, 2,
                  0, 0, 0, 0, 16);
      instruction(bytes, code, initialized ? 3 : 2, TALOS_RT_DB_OVERRIDE_STATE,
                  flags, 0, 1, 0, 2);
      put64(bytes, 32, imageChecksum(bytes));
      EXPECT_EQ(validateStandalone(bytes),
                initialized ? TALOS_RT_OK : TALOS_RT_INVALID_BYTECODE);
    }
  }
}

// IEEE 1800-2023 10.6.2: releasing a forced variable reveals its procedural
// assign value. The bytecode release reports that write like any store, so a
// bound native plane and the generated unknown summary see it (two-tier B1).
TEST(DesignBytecode, ReleaseRevealsAssignValueInBoundPlanes) {
  Fixture fixture;
  fixture.bytecode = makeSchedulerBytecode();
  {
    constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
    constexpr size_t layoutOffset = functionOffset + 96;
    constexpr size_t codeOffset = layoutOffset + layoutTableSize(4);
    constexpr size_t operandOffset = codeOffset + 7 * 32;
    constexpr size_t constantOffset = operandOffset + 4 * 8;
    auto &bytes = fixture.bytecode;
    // Register 2 becomes an 8-bit logic holding a known 5; the event handle
    // register moves up to keep the layouts in order.
    putLayout(bytes, layoutOffset, 4, 2, TALOS_RT_DBREG_LOGIC, 8, 56, 16);
    put32(bytes, layoutRecordAt(bytes, 3) + 4, 72);
    put64(bytes, functionOffset + 56, 104);
    put64(bytes, constantOffset + 16, 5);
    put64(bytes, constantOffset + 24, 0);
    // assign r = 8'ha5 with X in bit 2; force r = 5; release r.
    instruction(bytes, codeOffset, 3, TALOS_RT_DB_OVERRIDE_STATE,
                TALOS_RT_DB_OVERRIDE_ASSIGN, 0, 1, 0);
    instruction(bytes, codeOffset, 4, TALOS_RT_DB_OVERRIDE_STATE,
                TALOS_RT_DB_OVERRIDE_FORCE, 0, 1, 2);
    instruction(bytes, codeOffset, 5, TALOS_RT_DB_RELEASE_STATE,
                TALOS_RT_DB_OVERRIDE_FORCE, 0, 1);
    put64(bytes, 32, imageChecksum(bytes));
  }
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  alignas(8) std::array<uint64_t, 2> value{}, unknown{};
  ASSERT_EQ(talos_rt_v1_native_state_sync(
                context, reinterpret_cast<uint8_t *>(value.data()),
                reinterpret_cast<uint8_t *>(unknown.data()), 65),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  // The canonical state and the bound native plane both hold the assign.
  EXPECT_EQ(context->stateValue[0] & UINT64_C(0xff), UINT64_C(0xa5));
  EXPECT_EQ(context->stateUnknown[0] & UINT64_C(0xff), UINT64_C(0x04));
  EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0xa5));
  EXPECT_EQ(unknown[0] & UINT64_C(0xff), UINT64_C(0x04));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, SchedulerCommitsDelayedNBAAndDeferredEvent) {
  Fixture fixture;
  fixture.bytecode = makeSchedulerBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);

  talos_rt_design_cursor_v1 object{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &fixture.execution,
                reinterpret_cast<const uint8_t *>("top.value"), 9, &object),
            TALOS_RT_OK);
  std::array<uint64_t, 2> value{}, unknown{};
  ASSERT_EQ(talos_rt_v1_design_read(context, object, value.data(),
                                    unknown.data(), 65),
            TALOS_RT_OK);
  EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0xa5));
  EXPECT_EQ(unknown[0] & UINT64_C(0xff), UINT64_C(0x04));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ConstructsReservedPreponedEventHandle) {
  Fixture fixture;
  fixture.bytecode = makeSchedulerBytecode(
      /*stateHandle=*/0, TALOS_RT_STABLE_HANDLE_PREPONED_EVENT);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  EXPECT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, TriggeringCanonicalNullEventHasNoEffect) {
  Fixture fixture;
  fixture.bytecode =
      makeSchedulerBytecode(/*stateHandle=*/0, /*eventHandle=*/UINT64_MAX);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  EXPECT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  EXPECT_TRUE(context->events.empty());
  EXPECT_TRUE(context->scheduledDesignEvents.empty());
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ResolvesEncodedStaticStateHandlesByIdentity) {
  Fixture fixture;
  uint64_t stateHandle = talos_rt_v1_native_state_static_handle(1);
  ASSERT_NE(stateHandle, UINT64_MAX);
  fixture.bytecode = makeSchedulerBytecode(stateHandle);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 8),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);

  talos_rt_design_cursor_v1 object{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &fixture.execution,
                reinterpret_cast<const uint8_t *>("top.value"), 9, &object),
            TALOS_RT_OK);
  std::array<uint64_t, 2> value{}, unknown{};
  ASSERT_EQ(talos_rt_v1_design_read(context, object, value.data(),
                                    unknown.data(), 65),
            TALOS_RT_OK);
  EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0xa5));
  EXPECT_EQ(unknown[0] & UINT64_C(0xff), UINT64_C(0x04));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, CanonicalizesFlatHandlesToRegisteredStaticState) {
  Fixture fixture;
  fixture.bytecode = makeSchedulerBytecode(/*stateHandle=*/0);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 8),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);

  ASSERT_EQ(context->scheduledNBAs.size(), 1u);
  EXPECT_TRUE(context->scheduledDesignNBAs.empty());
  EXPECT_EQ(context->scheduledNBAs.front().bitOffset,
            talos_rt_v1_native_state_static_handle(1));

  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ResolvesFourStateDriversFromInitialHighImpedance) {
  Fixture fixture;
  fixture.bytecode = makeDriverBytecode();
  fixture.database = makeDatabase();
  put32(fixture.database, 240,
        designRecordKind(TALOS_RT_DESIGN_RECORD_NET, vpiNet));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.state_bit_count = 130;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 net{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &fixture.execution,
                reinterpret_cast<const uint8_t *>("top.value"), 9, &net),
            TALOS_RT_OK);
  std::array<uint64_t, 2> value{}, unknown{};
  ASSERT_EQ(
      talos_rt_v1_design_read(context, net, value.data(), unknown.data(), 65),
      TALOS_RT_OK);
  EXPECT_EQ(value[0], UINT64_MAX);
  EXPECT_EQ(value[1], 1u);
  EXPECT_EQ(unknown[0], UINT64_MAX);
  EXPECT_EQ(unknown[1], 1u);

  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_design_read(context, net, value.data(), unknown.data(), 65),
      TALOS_RT_OK);
  EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0xa5));
  EXPECT_EQ(unknown[0] & UINT64_C(0xff), UINT64_C(0x04));
  EXPECT_EQ(value[0] >> 8, UINT64_C(0x00ffffffffffffff));
  EXPECT_EQ(unknown[0] >> 8, UINT64_C(0x00ffffffffffffff));
  EXPECT_EQ(value[1], 1u);
  EXPECT_EQ(unknown[1], 1u);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

// IEEE 1800-2023 6.6.1, Table 6-2: a mirror driver
// (TALOS_RT_DB_DRIVER_MIRRORS_NET) is the lone strong contribution to the net
// bits it drives, and native drives leave its slot stale. Every query reads
// the net instead, and an interpreted store first refreshes the slot from it.
// The same image without the flag is the control: a stale slot changes it.
TEST(DesignBytecode, MirrorDriverQueriesReadTheNet) {
  struct Observed {
    uint16_t net = 0, driver = 0;
    uint32_t total = 0, one = 0;
    uint64_t read = 0, readUnknown = 0;
  };
  // `slot` is the driver's bit 3 plane pair; net bit 3 holds a known 1.
  auto observe = [](bool mirror, bool slotValue, bool slotUnknown) {
    Observed observed;
    Fixture fixture;
    fixture.bytecode = makeDriverBytecode();
    size_t stateOffset = get64(fixture.bytecode, 168);
    put32(fixture.bytecode, stateOffset + 32 + 4,
          driverFlags(6, 6) | (mirror ? TALOS_RT_DB_DRIVER_MIRRORS_NET : 0));
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
    // Retag `top.value` as the driver's record, slots [65, 130).
    fixture.database = makeDatabase();
    put32(fixture.database, 240,
          designRecordKind(TALOS_RT_DESIGN_RECORD_DRIVER, 0));
    put64(fixture.database, 240 + 80, 65);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.state_bit_count = 130;
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    fixture.entry = {&fixture.execution, 0, 0};
    talos_rt_context *context = nullptr;
    EXPECT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    if (!context)
      return observed;
    auto setState = [&](uint64_t offset, bool value, bool unknown) {
      uint64_t mask = UINT64_C(1) << (offset % 64);
      context->stateValue[offset / 64] =
          value ? context->stateValue[offset / 64] | mask
                : context->stateValue[offset / 64] & ~mask;
      context->stateUnknown[offset / 64] =
          unknown ? context->stateUnknown[offset / 64] | mask
                  : context->stateUnknown[offset / 64] & ~mask;
    };
    setState(3, true, false);
    setState(68, slotValue, slotUnknown);
    uint64_t netHandle = talos::designbytecode::encodeGlobalHandle(3);
    EXPECT_EQ(
        talos_rt_design_net_strength(context, netHandle, &observed.net, false),
        TALOS_RT_OK);
    EXPECT_EQ(talos_rt_design_driver_strength(context, 68, UINT64_MAX,
                                              &observed.driver, false),
              TALOS_RT_OK);
    uint32_t forced = 0, zero = 0, unknown = 0;
    EXPECT_EQ(talos_rt_count_design_drivers(context, netHandle, &forced,
                                            &observed.total, &zero,
                                            &observed.one, &unknown, false),
              TALOS_RT_OK);
    talos_rt_design_cursor_v1 record{};
    EXPECT_EQ(talos_rt_v1_design_lookup(
                  &fixture.execution,
                  reinterpret_cast<const uint8_t *>("top.value"), 9, &record),
              TALOS_RT_OK);
    std::array<uint64_t, 2> value{}, valueUnknown{};
    EXPECT_EQ(talos_rt_v1_design_read(context, record, value.data(),
                                      valueUnknown.data(), 65),
              TALOS_RT_OK);
    observed.read = (value[0] >> 3) & 1;
    observed.readUnknown = (valueUnknown[0] >> 3) & 1;
    // An interpreted store sees the refreshed old contribution.
    talos::designbytecode::Image image;
    EXPECT_TRUE(talos::designbytecode::loadValidatedImage(
        fixture.entry, context, image, /*inventoryOnly=*/true));
    talos::designbytecode::refreshMirrorDriverSlots(image, context, 65, 130);
    bool refreshed = (context->stateValue[1] >> 4 & 1) != 0 &&
                     (context->stateUnknown[1] >> 4 & 1) == 0;
    EXPECT_EQ(refreshed, mirror || (slotValue && !slotUnknown));
    talos_rt_v1_context_destroy(context);
    return observed;
  };
  Observed exact = observe(/*mirror=*/false, true, false);
  EXPECT_EQ(exact.total, 1u);
  EXPECT_EQ(exact.one, 1u);
  EXPECT_EQ(exact.read, 1u);
  EXPECT_EQ(exact.readUnknown, 0u);
  // The stale slot still holds its initial z: every query reads it.
  Observed stale = observe(/*mirror=*/false, true, true);
  EXPECT_NE(stale.net, exact.net);
  EXPECT_NE(stale.driver, exact.driver);
  EXPECT_NE(stale.total, exact.total);
  EXPECT_NE(stale.readUnknown, exact.readUnknown);
  Observed mirrored = observe(/*mirror=*/true, true, true);
  EXPECT_EQ(mirrored.net, exact.net);
  EXPECT_EQ(mirrored.driver, exact.driver);
  EXPECT_EQ(mirrored.total, exact.total);
  EXPECT_EQ(mirrored.one, exact.one);
  EXPECT_EQ(mirrored.read, exact.read);
  EXPECT_EQ(mirrored.readUnknown, exact.readUnknown);
}

TEST(DesignBytecode, ResolvesIEEEAmbiguousStrengthRangesBeforeFourState) {
  Fixture fixture;
  fixture.bytecode = makeStrengthDriverBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 260;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  auto setState = [&](uint64_t offset, bool value, bool unknown) {
    uint64_t mask = UINT64_C(1) << (offset % 64);
    if (value)
      context->stateValue[offset / 64] |= mask;
    else
      context->stateValue[offset / 64] &= ~mask;
    if (unknown)
      context->stateUnknown[offset / 64] |= mask;
    else
      context->stateUnknown[offset / 64] &= ~mask;
  };
  auto resolve = [&] {
    ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
  };

  // IEEE 1800-2017 28.12.3: strong L plus strong 0 becomes known 0. An
  // implementation that prematurely collapses L to x produces the wrong x.
  setState(65, false, true);
  setState(130, true, true);
  setState(195, false, false);
  resolve();
  EXPECT_EQ(context->stateValue[0] & 1, 0u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 0u);

  // The symmetric H case is the output of bufif1(1, x). A separate strong1
  // driver eliminates the weaker-or-equal ambiguous levels and yields 1.
  setState(65, true, true);
  setState(130, false, true);
  setState(195, true, false);
  resolve();
  EXPECT_EQ(context->stateValue[0] & 1, 1u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 0u);

  // Equal-strength opposite values span both polarities and resolve to x.
  setState(65, false, false);
  setState(130, true, true);
  setState(195, true, false);
  resolve();
  EXPECT_EQ(context->stateValue[0] & 1, 0u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 1u);

  // highz1 replaces a driven 1 with z and therefore contributes no drive.
  setState(65, true, false);
  setState(130, true, true);
  setState(195, true, true);
  resolve();
  EXPECT_EQ(context->stateValue[0] & 1, 1u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 1u);

  talos_rt_v1_context_destroy(context);
}

// A generated native schedule owns the state planes its code reads. These
// stand in for that ownership so a resolution can be observed reaching them.
struct SchedulePlanState {
  std::array<talos_rt_process_instance_v1 *, 2> actors{};
};

talos_rt_status planBind(void *opaque, talos_rt_context *, uint32_t slot,
                         talos_rt_process_instance_v1 *instance) {
  auto *state = static_cast<SchedulePlanState *>(opaque);
  if (!state || slot >= state->actors.size())
    return TALOS_RT_INVALID_ARGUMENT;
  state->actors[slot] = instance;
  return TALOS_RT_OK;
}

talos_rt_status planRun(void *, talos_rt_context *) { return TALOS_RT_OK; }

talos_rt_status planSnapshot(void *, talos_rt_context *context,
                             talos_rt_aot_deopt_snapshot *snapshot) {
  return talos_rt_v1_scheduler_snapshot_aot(context, snapshot);
}

TEST(DesignBytecode, ResolvedNetsReachGeneratedSchedulePlanes) {
  // IEEE 1800-2017 10.3.3: the value a delayed continuous assignment finally
  // publishes has to be the one the design reads. A generated schedule reads
  // its own state planes, so publishing only into the canonical image leaves
  // the design seeing the net's previous value forever.
  Fixture fixture;
  fixture.bytecode = makeStrengthDriverBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 260;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  SchedulePlanState state;
  std::vector<uint8_t> planValue((260 + 7) / 8, 0);
  std::vector<uint8_t> planUnknown((260 + 7) / 8, 0);
  talos_rt_native_schedule_plan plan{};
  plan.size = sizeof(plan);
  plan.graph_layout_checksum = fixture.execution.checksum;
  plan.mutable_state = &state;
  plan.mutable_state_size = sizeof(state);
  plan.actor_capacity = 2;
  plan.state_value = planValue.data();
  plan.state_unknown = planUnknown.data();
  plan.state_bit_count = 260;
  plan.bind = planBind;
  plan.run = planRun;
  plan.fallback_snapshot = planSnapshot;
  ASSERT_EQ(talos_rt_v1_scheduler_install_aot(context, &plan), TALOS_RT_OK);

  auto setState = [&](uint64_t offset, bool value, bool unknown) {
    uint64_t mask = UINT64_C(1) << (offset % 64);
    if (value)
      context->stateValue[offset / 64] |= mask;
    else
      context->stateValue[offset / 64] &= ~mask;
    if (unknown)
      context->stateUnknown[offset / 64] |= mask;
    else
      context->stateUnknown[offset / 64] &= ~mask;
  };
  // A strong1 driver against two weaker ambiguous ones resolves to a known 1.
  setState(65, true, true);
  setState(130, false, true);
  setState(195, true, false);
  ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
  EXPECT_EQ(context->stateValue[0] & 1, 1u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 0u);
  EXPECT_EQ(planValue[0] & 1, 1u);
  EXPECT_EQ(planUnknown[0] & 1, 0u);

  // Equal-strength opposite values resolve to x, so both planes change back.
  setState(65, false, false);
  setState(130, true, true);
  setState(195, true, false);
  ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
  EXPECT_EQ(context->stateValue[0] & 1, 0u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 1u);
  EXPECT_EQ(planValue[0] & 1, 0u);
  EXPECT_EQ(planUnknown[0] & 1, 1u);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ReadsExactDriverStrengthWithoutResolvedNetContamination) {
  Fixture fixture;
  fixture.bytecode = makeStrengthDriverBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 260;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  auto setState = [&](uint64_t offset, bool value, bool unknown) {
    uint64_t mask = UINT64_C(1) << (offset % 64);
    auto set = [&](auto &plane, bool bit) {
      plane[offset / 64] =
          bit ? plane[offset / 64] | mask : plane[offset / 64] & ~mask;
    };
    set(context->stateValue, value);
    set(context->stateUnknown, unknown);
  };
  auto read = [&](uint64_t low, uint64_t high, uint16_t expected) {
    uint16_t strengths = 0;
    EXPECT_EQ(
        talos_rt_design_driver_strength(context, low, high, &strengths, false),
        TALOS_RT_OK);
    EXPECT_EQ(strengths, expected);
  };
  // The paired gate drives strong 0; a separate strong 1 driver makes the net
  // unknown. Each object's own contribution remains independently readable.
  setState(65, false, false);
  setState(130, true, true);
  setState(195, true, false);
  ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
  EXPECT_EQ(context->stateUnknown[0] & 1, 1u);
  read(65, 130, uint16_t{1} << 1);
  read(195, UINT64_MAX, uint16_t{1} << 13);

  // The range represented by an unknown low bank must remain strong L, even
  // when another driver collapses the resolved net to a known 0.
  setState(65, false, true);
  setState(195, false, false);
  ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
  EXPECT_EQ(context->stateUnknown[0] & 1, 0u);
  read(65, 130, uint16_t{0x00fe});
  read(195, UINT64_MAX, uint16_t{1} << 1);

  // highz1 on the low bank means a logic 1 contributes Z, not 1. The next bit
  // is a distinct scalar selection inside the same wide driver descriptors.
  setState(65, true, false);
  read(65, 130, uint16_t{1} << 7);
  setState(66, true, true);
  setState(131, true, false);
  read(66, 131, uint16_t{1} << 13);
  auto oldValue = context->stateValue;
  auto oldUnknown = context->stateUnknown;
  auto oldScheduler = context->schedulerStatus;
  for (auto [low, high] : {std::pair<uint64_t, uint64_t>{0, UINT64_MAX},
                           {65, UINT64_MAX},
                           {130, UINT64_MAX},
                           {65, 131},
                           {65, 195},
                           {195, 130},
                           {260, UINT64_MAX}}) {
    uint16_t strengths = UINT16_MAX;
    EXPECT_EQ(
        talos_rt_design_driver_strength(context, low, high, &strengths, false),
        TALOS_RT_INVALID_HANDLE);
    EXPECT_EQ(strengths, 0u);
  }
  EXPECT_EQ(context->stateValue, oldValue);
  EXPECT_EQ(context->stateUnknown, oldUnknown);
  EXPECT_EQ(context->schedulerStatus, oldScheduler);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, DriverStrengthReadsCurrentNativePlanesAndDirtyRoots) {
  Fixture fixture;
  fixture.bytecode = makeStrengthDriverBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 260;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  std::vector<uint8_t> value((260 + 7) / 8, 0);
  std::vector<uint8_t> unknown(value.size(), 0);
  value[195 / 8] |= uint8_t{1} << (195 % 8);
  talos_rt_native_schedule_plan plan{};
  plan.size = sizeof(plan);
  plan.flags = TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE;
  plan.state_value = value.data();
  plan.state_unknown = unknown.data();
  plan.state_bit_count = 260;
  context->nativeSchedulePlan = &plan;
  uint16_t strengths = 0;
  ASSERT_EQ(talos_rt_design_driver_strength(context, 195, UINT64_MAX,
                                            &strengths, true),
            TALOS_RT_OK);
  EXPECT_EQ(strengths, uint16_t{1} << 13);
  // Canonical state still holds initial Z and is selected when direct-state
  // observation is disabled or when this exact native root is dirty.
  ASSERT_EQ(talos_rt_design_driver_strength(context, 195, UINT64_MAX,
                                            &strengths, false),
            TALOS_RT_OK);
  EXPECT_EQ(strengths, uint16_t{1} << 7);
  NativeStaticState state{};
  state.bitOffset = 195;
  state.bitWidth = 65;
  context->nativeStaticStates.emplace(17, state);
  context->nativeScheduleDirtyRootsPresent = true;
  context->nativeScheduleTransientDirtyRoots.insert(17);
  ASSERT_EQ(talos_rt_design_driver_strength(context, 195, UINT64_MAX,
                                            &strengths, true),
            TALOS_RT_OK);
  EXPECT_EQ(strengths, uint16_t{1} << 7);
  context->nativeScheduleTransientDirtyRoots.clear();
  context->nativeScheduleDirtyRootsPresent = false;
  ASSERT_EQ(talos_rt_design_driver_strength(context, 195, UINT64_MAX,
                                            &strengths, true),
            TALOS_RT_OK);
  EXPECT_EQ(strengths, uint16_t{1} << 13);
  context->nativeStaticStates.clear();
  context->nativeSchedulePlan = nullptr;
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ResolvesWiredNetTruthTablesWithStrengths) {
  for (uint8_t resolution : {uint8_t{3}, uint8_t{4}}) {
    SCOPED_TRACE(resolution == 3 ? "wand/triand" : "wor/trior");
    Fixture fixture;
    fixture.bytecode = makeStrengthDriverBytecode(resolution);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.state_bit_count = 260;
    fixture.execution.checksum = imageChecksum(fixture.bytecode);

    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    auto setState = [&](uint64_t offset, bool value, bool unknown) {
      uint64_t mask = UINT64_C(1) << (offset % 64);
      if (value)
        context->stateValue[offset / 64] |= mask;
      else
        context->stateValue[offset / 64] &= ~mask;
      if (unknown)
        context->stateUnknown[offset / 64] |= mask;
      else
        context->stateUnknown[offset / 64] &= ~mask;
    };
    auto resolve = [&](bool expectedValue, bool expectedUnknown) {
      ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
      EXPECT_EQ((context->stateValue[0] & 1) != 0, expectedValue);
      EXPECT_EQ((context->stateUnknown[0] & 1) != 0, expectedUnknown);
    };

    // Equal-strength 0/1 conflict: wired AND selects 0, wired OR selects 1.
    setState(65, false, false);
    setState(130, true, true);
    setState(195, true, false);
    resolve(resolution == 4, false);

    // Table 6-3/6-4: 0 combined with x is 0 for wand and x for wor.
    setState(65, false, false);
    setState(130, true, true);
    setState(195, false, true);
    resolve(false, resolution == 4);

    // The symmetric 1/x row is x for wand and 1 for wor.
    setState(65, true, true);
    setState(130, true, false);
    setState(195, false, true);
    resolve(resolution == 4, resolution == 3);

    // An undriven wired net retains the ordinary high-impedance identity.
    setState(65, true, true);
    setState(130, true, true);
    setState(195, true, true);
    resolve(true, true);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, WiredResolutionPreservesStrongerDriveDominance) {
  // IEEE 1800-2017 28.12.1: wired logic applies only to equal-strength
  // conflicts. A strong 0 beats a weak 1 even on wor, and vice versa on wand.
  EXPECT_EQ(
      talos_rt_v1_strength_resolve_kind(uint16_t{1} << 1, uint16_t{1} << 10, 4),
      uint16_t{1} << 1);
  EXPECT_EQ(
      talos_rt_v1_strength_resolve_kind(uint16_t{1} << 4, uint16_t{1} << 13, 3),
      uint16_t{1} << 13);
}

TEST(DesignBytecode, ResolvesImplicitPullAndSupplyNetDrives) {
  // IEEE 1800-2017 6.6.5, 6.6.6, and 28.15: tri0/tri1 contribute an
  // implicit pull drive, while supply0/supply1 contribute a supply drive.
  for (uint8_t resolution : {uint8_t{5}, uint8_t{6}, uint8_t{7}, uint8_t{8}}) {
    SCOPED_TRACE(static_cast<unsigned>(resolution));
    Fixture fixture;
    fixture.bytecode = makeStrengthDriverBytecode(resolution);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.state_bit_count = 260;
    fixture.execution.checksum = imageChecksum(fixture.bytecode);

    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    bool implicitValue = resolution == 6 || resolution == 8;
    EXPECT_EQ((context->stateValue[0] & 1) != 0, implicitValue);
    EXPECT_EQ(context->stateUnknown[0] & 1, 0u);

    auto setState = [&](uint64_t offset, bool value, bool unknown) {
      uint64_t mask = UINT64_C(1) << (offset % 64);
      if (value)
        context->stateValue[offset / 64] |= mask;
      else
        context->stateValue[offset / 64] &= ~mask;
      if (unknown)
        context->stateUnknown[offset / 64] |= mask;
      else
        context->stateUnknown[offset / 64] &= ~mask;
    };
    setState(65, true, true);
    setState(130, true, true);
    setState(195, !implicitValue, false);
    ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
    bool expected = resolution >= 7 ? implicitValue : !implicitValue;
    EXPECT_EQ((context->stateValue[0] & 1) != 0, expected);
    EXPECT_EQ(context->stateUnknown[0] & 1, 0u);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, PullNetConflictsWithEqualPullStrength) {
  for (uint8_t resolution : {uint8_t{5}, uint8_t{6}}) {
    Fixture fixture;
    fixture.bytecode = makeStrengthDriverBytecode(resolution);
    size_t state = get64(fixture.bytecode, 168);
    put32(fixture.bytecode, state + 96 + 4,
          driverFlags(5, 5) | resolutionFlags(resolution, true));
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.state_bit_count = 260;
    fixture.execution.checksum = imageChecksum(fixture.bytecode);

    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    auto setState = [&](uint64_t offset, bool value, bool unknown) {
      uint64_t mask = UINT64_C(1) << (offset % 64);
      if (value)
        context->stateValue[offset / 64] |= mask;
      else
        context->stateValue[offset / 64] &= ~mask;
      if (unknown)
        context->stateUnknown[offset / 64] |= mask;
      else
        context->stateUnknown[offset / 64] &= ~mask;
    };
    setState(65, true, true);
    setState(130, true, true);
    setState(195, resolution == 5, false);
    ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
    EXPECT_EQ(context->stateValue[0] & 1, 0u);
    EXPECT_EQ(context->stateUnknown[0] & 1, 1u);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, RetainsDefaultTriregChargeIndefinitely) {
  Fixture fixture;
  fixture.bytecode = makeStrengthDriverBytecode(9);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 260;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  auto state = [&](uint64_t offset) {
    return std::pair((context->stateValue[offset / 64] &
                      (UINT64_C(1) << (offset % 64))) != 0,
                     (context->stateUnknown[offset / 64] &
                      (UINT64_C(1) << (offset % 64))) != 0);
  };
  auto setState = [&](uint64_t offset, bool value, bool unknown) {
    uint64_t mask = UINT64_C(1) << (offset % 64);
    if (value)
      context->stateValue[offset / 64] |= mask;
    else
      context->stateValue[offset / 64] &= ~mask;
    if (unknown)
      context->stateUnknown[offset / 64] |= mask;
    else
      context->stateUnknown[offset / 64] &= ~mask;
  };
  auto resolve = [&] {
    ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
  };

  // IEEE 1800-2017 6.7.1: trireg starts at x, not z.
  EXPECT_EQ(state(0), std::pair(false, true));
  setState(65, true, true);
  setState(130, true, true);

  // IEEE 1800-2017 6.6.4: a non-z driver enters the driven state, and all-z
  // drivers enter the capacitive state without propagating z.
  setState(195, true, false);
  resolve();
  EXPECT_EQ(state(0), std::pair(true, false));
  setState(195, true, true);
  resolve();
  EXPECT_EQ(state(0), std::pair(true, false));
  // IEEE 1800-2023 28.15.2: the charge drives at the declared strength, which
  // defaults to medium.
  auto strengthOfNet = [&] {
    uint16_t strengths = 0;
    EXPECT_EQ(talos_rt_design_net_strength(context, 0, &strengths, false),
              TALOS_RT_OK);
    return strengths;
  };
  EXPECT_EQ(strengthOfNet(), uint16_t{1} << (7 + 2));

  setState(195, false, false);
  resolve();
  EXPECT_EQ(state(0), std::pair(false, false));
  setState(195, true, true);
  resolve();
  EXPECT_EQ(state(0), std::pair(false, false));
  EXPECT_EQ(strengthOfNet(), uint16_t{1} << (7 - 2));

  setState(195, false, true);
  resolve();
  EXPECT_EQ(state(0), std::pair(false, true));
  setState(195, true, true);
  resolve();
  EXPECT_EQ(state(0), std::pair(false, true));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, RetainsEffectiveCollapsedTriregChargeAcrossAliases) {
  Fixture fixture;
  fixture.bytecode = makeConnectedDriverBytecode();
  size_t stateOffset = get64(fixture.bytecode, 168);
  size_t connectivity = get64(fixture.bytecode, 184);
  put32(fixture.bytecode, stateOffset + 4, 1);
  put32(fixture.bytecode, stateOffset + 32 + 4, 1u | resolutionFlags(9, false));
  put32(fixture.bytecode, stateOffset + 64 + 4,
        driverFlags(6, 6) | resolutionFlags(9, true));
  fixture.bytecode[connectivity + 24] = 0;
  fixture.bytecode[connectivity + 25] = 9;
  fixture.bytecode[connectivity + 26] = 6;
  put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 195;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  auto setDriver = [&](bool value, bool unknown) {
    uint64_t mask = UINT64_C(1) << (130 % 64);
    if (value)
      context->stateValue[130 / 64] |= mask;
    else
      context->stateValue[130 / 64] &= ~mask;
    if (unknown)
      context->stateUnknown[130 / 64] |= mask;
    else
      context->stateUnknown[130 / 64] &= ~mask;
    ASSERT_EQ(talos_rt_resolve_design_drivers(context, 130, 131), TALOS_RT_OK);
  };
  auto expectAliases = [&](bool value, bool unknown) {
    EXPECT_EQ((context->stateValue[0] & 1) != 0, value);
    EXPECT_EQ((context->stateUnknown[0] & 1) != 0, unknown);
    EXPECT_EQ((context->stateValue[1] & 2) != 0, value);
    EXPECT_EQ((context->stateUnknown[1] & 2) != 0, unknown);
  };
  expectAliases(false, true);
  setDriver(true, false);
  expectAliases(true, false);
  setDriver(true, true);
  expectAliases(true, false);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, SharesCollapsedTriregChargeByDeclaredStrength) {
  Fixture fixture;
  fixture.bytecode = makeConnectedDriverBytecode();
  size_t stateOffset = get64(fixture.bytecode, 168);

  // IEEE 1800-2017 28.16 and 28.16.2: both aliases are trireg nets. Net zero
  // retains a small-strength zero and net one retains a large-strength one.
  // When the active driver is z, the large stored charge wins and the result
  // is shared atomically by the whole connected component.
  put32(fixture.bytecode, stateOffset + 4,
        1u | resolutionFlags(9, false) | (1u << 7));
  put32(fixture.bytecode, stateOffset + 32 + 4,
        1u | resolutionFlags(9, false) | (3u << 7));
  put32(fixture.bytecode, stateOffset + 64 + 4,
        driverFlags(6, 6) | resolutionFlags(9, true));
  size_t connectivity = get64(fixture.bytecode, 184);
  fixture.bytecode[connectivity + 24] = 9;
  fixture.bytecode[connectivity + 25] = 9;
  put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 195;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  auto setState = [&](uint64_t offset, bool value, bool unknown) {
    uint64_t mask = UINT64_C(1) << (offset % 64);
    if (value)
      context->stateValue[offset / 64] |= mask;
    else
      context->stateValue[offset / 64] &= ~mask;
    if (unknown)
      context->stateUnknown[offset / 64] |= mask;
    else
      context->stateUnknown[offset / 64] &= ~mask;
  };
  setState(0, false, false);
  setState(65, true, false);
  setState(130, true, true);
  ASSERT_EQ(talos_rt_resolve_design_drivers(context, 130, 131), TALOS_RT_OK);
  EXPECT_EQ((context->stateValue[0] & 1) != 0, true);
  EXPECT_EQ((context->stateUnknown[0] & 1) != 0, false);
  EXPECT_EQ((context->stateValue[1] & 2) != 0, true);
  EXPECT_EQ((context->stateUnknown[1] & 2) != 0, false);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, PublishesSplitStrengthBanksAtomically) {
  Fixture fixture;
  fixture.bytecode = makeStrengthDriverBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 260;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  auto setState = [&](uint64_t offset, bool value, bool unknown) {
    uint64_t mask = UINT64_C(1) << (offset % 64);
    if (value)
      context->stateValue[offset / 64] |= mask;
    else
      context->stateValue[offset / 64] &= ~mask;
    if (unknown)
      context->stateUnknown[offset / 64] |= mask;
    else
      context->stateUnknown[offset / 64] &= ~mask;
  };
  setState(0, false, false);
  setState(65, false, false);
  context->signalDiagnosticsEnabled = true;
  struct {
    talos_rt_wait_record_v1 wait;
    talos_rt_wait_entry_v1 entry;
  } waitRecord{{TALOS_RT_VERSION, TALOS_RT_SUSPEND_EDGE, 0, 1, 0, 0},
               {0, TALOS_RT_WAIT_EDGE_CHANGE, 1}};
  std::vector<std::unique_ptr<SignalSubscription>> subscriptions;
  std::unique_ptr<SignalWaitLatch> latch;
  ASSERT_TRUE(talos_rt_register_signal_wait_unlocked(context, &waitRecord.wait,
                                                     subscriptions, latch));

  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  EXPECT_EQ(context->stateValue[0] & 1, 1u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 0u);
  ASSERT_TRUE(latch);
  EXPECT_TRUE(latch->triggered);
  // Two physical driver-state publications and one resolved-net transition.
  // Resolving after the low bank as well would add a spurious fourth one.
  EXPECT_EQ(context->signalDiagnostics.publications, 3u);

  talos_rt_unregister_signal_wait_unlocked(context, subscriptions);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ResolvesDriversAcrossLogicalNetAliases) {
  Fixture fixture;
  fixture.bytecode = makeConnectedDriverBytecode();
  fixture.database = makeDatabase();
  put32(fixture.database, 240,
        designRecordKind(TALOS_RT_DESIGN_RECORD_NET, vpiNet));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.state_bit_count = 195;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 alias{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &fixture.execution,
                reinterpret_cast<const uint8_t *>("top.value"), 9, &alias),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  std::array<uint64_t, 2> value{}, unknown{};
  ASSERT_EQ(
      talos_rt_v1_design_read(context, alias, value.data(), unknown.data(), 65),
      TALOS_RT_OK);
  EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0xa5));
  EXPECT_EQ(unknown[0] & UINT64_C(0xff), UINT64_C(0x04));
  // IEEE 1800-2023 38.34: a write to one alias of a driven net puts the value
  // on every alias (net one is state bits 65..129) and holds it while the
  // driver keeps its value: running the driving process again stores the
  // same contribution and leaves the put in place.
  std::array<uint64_t, 2> put{UINT64_C(0x3c), 0}, putUnknown{};
  EXPECT_EQ(talos_rt_v1_design_write(context, alias, put.data(),
                                     putUnknown.data(), 65),
            TALOS_RT_OK);
  auto expectHeld = [&] {
    ASSERT_EQ(talos_rt_v1_design_read(context, alias, value.data(),
                                      unknown.data(), 65),
              TALOS_RT_OK);
    EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0x3c));
    EXPECT_EQ(unknown[0] & UINT64_C(0xff), 0u);
    EXPECT_EQ((context->stateValue[1] >> 1) & UINT64_C(0xff), UINT64_C(0x3c));
    EXPECT_EQ((context->stateUnknown[1] >> 1) & UINT64_C(0xff), 0u);
  };
  expectHeld();
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  expectHeld();
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, UsesDominatingWiredKindAcrossNetAliases) {
  for (bool rhsDominates : {false, true}) {
    SCOPED_TRACE(rhsDominates ? "wor dominates" : "wand dominates");
    Fixture fixture;
    fixture.bytecode = makeMixedWiredDriverBytecode(rhsDominates);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.state_bit_count = 260;
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);

    // The wor-side driver is 1 and the wand-side driver is 0. Both aliases
    // publish the result selected by the dominating port endpoint.
    context->stateValue[130 / 64] |= UINT64_C(1) << (130 % 64);
    context->stateValue[195 / 64] &= ~(UINT64_C(1) << (195 % 64));
    context->stateUnknown[130 / 64] &= ~(UINT64_C(1) << (130 % 64));
    context->stateUnknown[195 / 64] &= ~(UINT64_C(1) << (195 % 64));
    ASSERT_EQ(talos_rt_resolve_design_drivers(context, 130, 260), TALOS_RT_OK);
    EXPECT_EQ((context->stateValue[0] & 1) != 0, rhsDominates);
    EXPECT_EQ((context->stateValue[1] & 2) != 0, rhsDominates);
    EXPECT_EQ(context->stateUnknown[0] & 1, 0u);
    EXPECT_EQ(context->stateUnknown[1] & 2, 0u);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, AcceptsMultipleDominatingEndpointsOfOneWiredKind) {
  Fixture fixture;
  fixture.bytecode = makeMultiSinkWiredDriverBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 260;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, AcceptsDisjointUWireDriverComponents) {
  Fixture fixture;
  fixture.bytecode = makeMixedUWireDriverBytecode(false);
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 195;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, AcceptsLegacyMixedUWireWithoutDominanceFlags) {
  Fixture fixture;
  fixture.bytecode = makeMixedUWireDriverBytecode(false);
  size_t connectivity = fixture.bytecode.size() - 32;
  fixture.bytecode[connectivity + 26] = 0;
  put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 195;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, UsesOnlyDominatingCollapsedNetImplicitDrive) {
  Fixture fixture;
  fixture.bytecode = makeConnectedDriverBytecode();
  size_t state = get64(fixture.bytecode, 168);
  size_t connectivity = get64(fixture.bytecode, 184);
  put32(fixture.bytecode, state + 4, 1u | resolutionFlags(5, false)); // tri0
  put32(fixture.bytecode, state + 32 + 4,
        1u | resolutionFlags(3, false)); // wand
  put32(fixture.bytecode, state + 64 + 4,
        driverFlags(6, 6) | resolutionFlags(3, true));
  fixture.bytecode[connectivity + 24] = 5;
  fixture.bytecode[connectivity + 25] = 3;
  fixture.bytecode[connectivity + 26] = 6;
  put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 195;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  // IEEE 1800-2017 23.3.3.7: the dominating wand supplies the collapsed
  // net type, so the dominated tri0 declaration contributes no pull0 drive.
  EXPECT_EQ(context->stateValue[0] & 1, 1u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 1u);
  EXPECT_EQ((context->stateValue[1] >> 1) & 1, 1u);
  EXPECT_EQ((context->stateUnknown[1] >> 1) & 1, 1u);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, SupplyDominanceDisablesCollapsedUWireDriverLimit) {
  Fixture fixture;
  fixture.bytecode = makeMixedUWireDriverBytecode(true);
  size_t state = get64(fixture.bytecode, 168);
  size_t connectivity = get64(fixture.bytecode, 184);
  put32(fixture.bytecode, state + 4, 1u | resolutionFlags(2, false));
  put32(fixture.bytecode, state + 32 + 4, 1u | resolutionFlags(7, false));
  put32(fixture.bytecode, state + 64 + 4,
        driverFlags(6, 6) | resolutionFlags(7, true));
  put32(fixture.bytecode, connectivity - 32 + 4,
        driverFlags(6, 6) | resolutionFlags(7, true));
  fixture.bytecode[connectivity + 24] = 2;
  fixture.bytecode[connectivity + 25] = 7;
  fixture.bytecode[connectivity + 26] = 6;
  put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.state_bit_count = 195;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  EXPECT_EQ(context->stateValue[0] & 1, 0u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 0u);
  talos_rt_v1_context_destroy(context);
}

// The net alias cache's tables share one dense index over the sorted net
// ranges and one root vector (two-tier B4). Lists keep each root's entries in
// insertion order, a root without entries is found and empty, a non-root
// member or a bit outside every net is not a key, and the containing-net
// lookup returns the net holding a bit, none in a gap.
TEST(DesignBytecode, NetBitTablesShareOneComponentIndex) {
  struct Range {
    uint64_t valueOffset, width;
  };
  auto components = std::make_shared<NetComponentIndex>();
  // Nets [10, 13) and [20, 22): dense indices 0-2 and 3-4. Components
  // {10, 12, 20}, {11}, {21}; a root is the lowest member bit.
  components->bits.assign(std::vector<Range>{{10, 3}, {20, 2}});
  components->rootByIndex = {10, 11, 10, 10, 21};
  EXPECT_EQ(components->bits.size(), 5u);
  EXPECT_EQ(components->bits.find(9), UINT64_MAX);
  EXPECT_EQ(components->bits.find(13), UINT64_MAX);
  EXPECT_EQ(components->bits.find(21), 4u);
  EXPECT_EQ(components->bits.range(12), 0u);
  EXPECT_EQ(components->bits.range(20), 1u);
  EXPECT_EQ(components->bits.range(22), SIZE_MAX);
  EXPECT_EQ(components->bits.range(15), SIZE_MAX);
  EXPECT_EQ(components->rootIndex(10), 0u);
  EXPECT_EQ(components->rootIndex(12), UINT64_MAX);

  NetRootByBit roots;
  roots.assign(components);
  EXPECT_EQ(roots.at(20), 10u);
  EXPECT_EQ(roots.find(15), roots.end());

  NetRootLists<int> lists;
  lists.assign(components, {{0, 7}, {4, 1}, {0, 3}, {0, 5}});
  auto ten = lists.find(10);
  ASSERT_NE(ten, lists.end());
  EXPECT_EQ(std::vector<int>(ten->second.begin(), ten->second.end()),
            (std::vector<int>{7, 3, 5}));
  ASSERT_NE(lists.find(11), lists.end());
  EXPECT_TRUE(lists.find(11)->second.empty());
  EXPECT_EQ(lists.at(21).front(), 1);
  EXPECT_EQ(lists.find(12), lists.end());
  EXPECT_EQ(lists.find(30), lists.end());

  NetRootLists<int> none;
  none.assign(components, {});
  ASSERT_NE(none.find(21), none.end());
  EXPECT_TRUE(none.find(21)->second.empty());

  NetAliasCache cache;
  cache.nets = {{10, 10, 3, true, false, {}}, {20, 20, 2, false, false, {}}};
  cache.components = components;
  ASSERT_EQ(cache.netContaining(21), &cache.nets[1]);
  EXPECT_EQ(cache.netContaining(10), &cache.nets[0]);
  EXPECT_EQ(cache.netContaining(15), nullptr);
  EXPECT_EQ(cache.netContaining(22), nullptr);

  NetResolutionByRoot resolutions;
  resolutions.assign(components, {10, 11, 12, 20, 21}, {4, 2, 0, 0, 7});
  EXPECT_EQ(resolutions.at(11), 2);
  using RootResolutions = std::vector<std::pair<uint64_t, uint8_t>>;
  EXPECT_EQ(RootResolutions(resolutions.begin(), resolutions.end()),
            (RootResolutions{{10, 4}, {11, 2}, {21, 7}}));
#if defined(__cpp_exceptions)
  EXPECT_THROW(resolutions.at(20), std::out_of_range);
  EXPECT_THROW(lists.at(12), std::out_of_range);
#endif
}

// Two-tier B4: the net-component checks run over dense net-bit indices. Each
// case changes one field of an accepted image and must be rejected.

TEST(DesignBytecode, RejectsInvalidCollapsedNetComponents) {
  auto accepted = [](std::vector<uint8_t> bytes, uint64_t stateBits = 195) {
    put64(bytes, 32, imageChecksum(bytes));
    Fixture fixture;
    fixture.bytecode = std::move(bytes);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.state_bit_count = stateBits;
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    talos_rt_status status =
        talos_rt_v1_context_create_for_design(&fixture.execution, &context);
    if (status == TALOS_RT_OK)
      talos_rt_v1_context_destroy(context);
    return status == TALOS_RT_OK;
  };
  // Both drivers reach one effective uwire component (IEEE 1800-2023 6.6.2).
  EXPECT_TRUE(accepted(makeMixedUWireDriverBytecode(false)));
  EXPECT_FALSE(accepted(makeMixedUWireDriverBytecode(true)));

  // Mixed wand/wor aliases must carry the port dominance that selects the
  // collapsed net's kind (23.3.3.7).
  std::vector<uint8_t> wired = makeMixedWiredDriverBytecode(false);
  EXPECT_TRUE(accepted(wired, 260));
  wired[wired.size() - 32 + 26] = 0;
  EXPECT_FALSE(accepted(wired, 260));

  // A wire endpoint cannot dominate a wand endpoint.
  std::vector<uint8_t> wand = makeConnectedDriverBytecode();
  size_t state = get64(wand, 168);
  size_t connectivity = get64(wand, 184);
  put32(wand, state + 32 + 4, 1u | resolutionFlags(3, false));
  put32(wand, state + 64 + 4, driverFlags(6, 6) | resolutionFlags(3, true));
  wand[connectivity + 24] = 0;
  wand[connectivity + 25] = 3;
  wand[connectivity + 26] = 6;
  EXPECT_TRUE(accepted(wand));
  wand[connectivity + 26] = 2;
  EXPECT_FALSE(accepted(wand));
}

struct VPILifecycleProbe {
  int calls = 0;
  int lastReason = 0;
  p_cb_data registration = nullptr;
  p_cb_data invocation = nullptr;
  bool actionFieldsWereNull = false;
  bool mutateInvocation = false;
  bool removeSelf = false;
  bool removePeer = false;
  bool registerSameReason = false;
  vpiHandle self = nullptr;
  vpiHandle peer = nullptr;
  vpiHandle registered = nullptr;
};

PLI_INT32 lifecycleProbeCallback(p_cb_data data) {
  auto *probe = reinterpret_cast<VPILifecycleProbe *>(data->user_data);
  ++probe->calls;
  probe->lastReason = data->reason;
  probe->invocation = data;
  probe->actionFieldsWereNull = data->obj == nullptr && data->time == nullptr &&
                                data->value == nullptr && data->index == 0;
  if (probe->removePeer) {
    EXPECT_EQ(vpi_remove_cb(probe->peer), 1);
  }
  if (probe->removeSelf) {
    EXPECT_EQ(vpi_remove_cb(probe->self), 1);
  }
  if (probe->registerSameReason) {
    s_cb_data nested{};
    nested.reason = data->reason;
    nested.cb_rtn = lifecycleProbeCallback;
    nested.user_data = reinterpret_cast<PLI_BYTE8 *>(probe);
    probe->registered = vpi_register_cb(&nested);
  }
  if (probe->mutateInvocation) {
    data->reason = -1;
    data->cb_rtn = nullptr;
    data->user_data = nullptr;
  }
  return 73;
}

PLI_INT32 systemTfCall(PLI_BYTE8 *userData) {
  return userData ? *reinterpret_cast<unsigned char *>(userData) : 0;
}

PLI_INT32 systemTfCompile(PLI_BYTE8 *userData) { return userData ? 17 : 0; }

PLI_INT32 systemTfSize(PLI_BYTE8 *userData) { return userData ? 65 : 32; }

struct VPIRegistrationProbe {
  std::vector<int> reasons;
  VPILifecycleProbe start;
  VPILifecycleProbe end;
};

PLI_INT32 registerLaterLifecycleCallbacks(p_cb_data data) {
  auto *probe = reinterpret_cast<VPIRegistrationProbe *>(data->user_data);
  probe->reasons.push_back(data->reason);
  s_cb_data start{};
  start.reason = cbStartOfSimulation;
  start.cb_rtn = lifecycleProbeCallback;
  start.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe->start);
  probe->start.self = vpi_register_cb(&start);
  s_cb_data end{};
  end.reason = cbEndOfSimulation;
  end.cb_rtn = lifecycleProbeCallback;
  end.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe->end);
  probe->end.self = vpi_register_cb(&end);
  char rootName[] = "$root";
  EXPECT_NE(vpi_handle_by_name(rootName, nullptr), nullptr);
  return 0;
}

struct VPIDestroyProbe {
  talos_rt_context *context = nullptr;
  bool destroyReturned = false;
  bool vpiRemainedUsable = false;
};

PLI_INT32 destroyContextFromCallback(p_cb_data data) {
  auto *probe = reinterpret_cast<VPIDestroyProbe *>(data->user_data);
  talos_rt_v1_context_destroy(probe->context);
  probe->destroyReturned = true;
  s_vpi_vlog_info info{};
  probe->vpiRemainedUsable = vpi_get_vlog_info(&info) == 1;
  return 0;
}

PLI_INT32 shutdownVPIFromCallback(p_cb_data data) {
  auto *probe = reinterpret_cast<VPIDestroyProbe *>(data->user_data);
  talos_rt_v1_vpi_shutdown(probe->context);
  probe->destroyReturned = true;
  s_vpi_vlog_info info{};
  probe->vpiRemainedUsable = vpi_get_vlog_info(&info) == 1;
  return 0;
}

TEST(VPI, StaticChangeBindingMatchesPackedRootAndBitSelectors) {
  Fixture fixture;
  put64(fixture.database, 240 + 56, 16);
  put64(fixture.database, 240 + 64, 15);
  put64(fixture.database, 336 + 8, 16);
  put64(fixture.database, 336 + 16, 15);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      owner(context, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  auto object = vpi_handle_by_name(const_cast<char *>("top.value"), nullptr);
  ASSERT_NE(object, nullptr);
  s_vpi_value value{};
  value.format = vpiIntVal;
  value.value.integer = 0x8421;
  vpi_put_value(object, &value, nullptr, vpiNoDelay);
  for (int32_t format :
       {vpiSuppressVal, vpiBinStrVal, vpiOctStrVal, vpiDecStrVal, vpiHexStrVal,
        vpiScalarVal, vpiIntVal, vpiRealVal, vpiStringVal, vpiTimeVal,
        vpiVectorVal, vpiObjTypeVal}) {
    SCOPED_TRACE(format);
    VPIStaticChangeTarget target;
    ASSERT_EQ(talos_rt_vpi_bind_static_change_target(context, object, format,
                                                     &target),
              TALOS_RT_OK);
    EXPECT_EQ(target.object.offset, 240u);
    EXPECT_EQ(target.rootStateOffset, 0u);
    EXPECT_EQ(target.rootWidth, 16u);
    EXPECT_EQ(target.selectedOffset, 0u);
    EXPECT_EQ(target.selectedWidth, 16u);
    EXPECT_EQ(target.objectType, vpiReg);
    EXPECT_EQ(target.valueFormat,
              format == vpiObjTypeVal ? vpiVectorVal : format);
    EXPECT_TRUE(target.fourState);
    EXPECT_FALSE(target.isSigned);
  }
  for (unsigned index = 0; index != 16; ++index) {
    SCOPED_TRACE(index);
    auto bit = vpi_handle_by_index(object, index);
    ASSERT_NE(bit, nullptr);
    VPIStaticChangeTarget target;
    ASSERT_EQ(talos_rt_vpi_bind_static_change_target(context, bit,
                                                     vpiObjTypeVal, &target),
              TALOS_RT_OK);
    EXPECT_EQ(target.rootWidth, 16u);
    EXPECT_EQ(target.selectedOffset, index);
    EXPECT_EQ(target.selectedWidth, 1u);
    EXPECT_EQ(target.objectType, vpiRegBit);
    EXPECT_EQ(target.valueFormat, vpiScalarVal);
    s_vpi_value actual{};
    actual.format = vpiIntVal;
    vpi_get_value(bit, &actual);
    EXPECT_EQ(actual.value.integer, (0x8421 >> index) & 1);
    EXPECT_EQ(vpi_release_handle(bit), 1);
  }
  vpi_get_value(object, &value);
  EXPECT_EQ(value.value.integer, 0x8421);
  EXPECT_EQ(vpi_release_handle(object), 1);
}

TEST(VPI, StaticChangeBindingDeclinesUnsupportedOrInvalidObjectsCleanly) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      owner(context, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  auto object = vpi_handle_by_name(const_cast<char *>("top.value"), nullptr);
  auto scope = vpi_handle_by_name(const_cast<char *>("top"), nullptr);
  ASSERT_NE(object, nullptr);
  ASSERT_NE(scope, nullptr);
  auto check = [&](talos_rt_context *candidateContext, vpiHandle candidate,
                   int32_t format, talos_rt_status expected) {
    VPIStaticChangeTarget target;
    target.object.offset = target.rootWidth = target.selectedWidth = 99;
    target.fourState = target.isSigned = true;
    EXPECT_EQ(talos_rt_vpi_bind_static_change_target(
                  candidateContext, candidate, format, &target),
              expected);
    EXPECT_EQ(target.object.offset, 0u);
    EXPECT_EQ(target.rootWidth, 0u);
    EXPECT_EQ(target.selectedWidth, 0u);
    EXPECT_FALSE(target.fourState);
    EXPECT_FALSE(target.isSigned);
  };
  {
    // A 65-bit root binds: IEEE 1800-2023 38.36.1 limits cbValueChange by
    // kind of object, not by width.
    VPIStaticChangeTarget target;
    ASSERT_EQ(talos_rt_vpi_bind_static_change_target(context, object, vpiIntVal,
                                                     &target),
              TALOS_RT_OK);
    EXPECT_EQ(target.rootWidth, 65u);
    EXPECT_EQ(target.selectedWidth, 65u);
  }
  check(context, object, vpiStrengthVal, TALOS_RT_TIER_UNAVAILABLE);
  check(context, object, 99999, TALOS_RT_INVALID_ARGUMENT);
  check(context, scope, vpiIntVal, TALOS_RT_TIER_UNAVAILABLE);
  check(nullptr, object, vpiIntVal, TALOS_RT_INVALID_ARGUMENT);
  check(context, nullptr, vpiIntVal, TALOS_RT_INVALID_ARGUMENT);
  talos_rt_context *other = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create(&other), TALOS_RT_OK);
  check(other, object, vpiIntVal, TALOS_RT_INVALID_LIFECYCLE);
  talos_rt_v1_context_destroy(other);
  EXPECT_EQ(talos_rt_vpi_bind_static_change_target(context, object, vpiIntVal,
                                                   nullptr),
            TALOS_RT_INVALID_ARGUMENT);
  s_cb_data data{};
  data.reason = cbEndOfSimulation;
  data.cb_rtn = +[](p_cb_data) -> PLI_INT32 { return 0; };
  auto callback = vpi_register_cb(&data);
  ASSERT_NE(callback, nullptr);
  check(context, callback, vpiIntVal, TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(vpi_remove_cb(callback), 1);
  EXPECT_EQ(vpi_release_handle(object), 1);
  check(context, object, vpiIntVal, TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(vpi_release_handle(scope), 1);
}

TEST(VPI, StartupRequiresAnObservableDesignAndOwnsOneContext) {
  EXPECT_EQ(talos_rt_v1_vpi_startup(nullptr, nullptr, 0),
            TALOS_RT_INVALID_ARGUMENT);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create(&context), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0),
            TALOS_RT_PERMISSION_DENIED);
  talos_rt_v1_context_destroy(context);

  Fixture fixture;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 1),
            TALOS_RT_INVALID_ARGUMENT);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_vpi_start_simulation(context),
            TALOS_RT_INVALID_ARGUMENT);
  talos_rt_v1_vpi_end_simulation(context);
  talos_rt_v1_vpi_end_simulation(context);
  talos_rt_v1_vpi_shutdown(context);

  char rootName[] = "$root";
  EXPECT_EQ(vpi_handle_by_name(rootName, nullptr), nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, CurrentFrameNullQueryIsQuietOutsideProceduralExecution) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  // IEEE 1800-2023 37.43 detail 4: NULL is the defined reference for the
  // current-frame query. There is no active procedural frame between
  // scheduler invocations.
  EXPECT_EQ(vpi_handle(vpiFrame, nullptr), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  // IEEE 1800-2023 37.44 has no NULL-root thread iteration.
  EXPECT_EQ(vpi_iterate(vpiThread, nullptr), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ContextDestroyRevokesAndFreesStateAcrossThreads) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char rootName[] = "$root";
  ASSERT_NE(vpi_handle_by_name(rootName, nullptr), nullptr);
  s_cb_data callback{};
  callback.reason = cbEndOfSimulation;
  callback.cb_rtn = lifecycleProbeCallback;
  ASSERT_NE(vpi_register_cb(&callback), nullptr);

  talos_rt_status duplicateStartup = TALOS_RT_OK;
  std::thread starter(
      [&] { duplicateStartup = talos_rt_v1_vpi_startup(context, nullptr, 0); });
  starter.join();
  EXPECT_EQ(duplicateStartup, TALOS_RT_INVALID_ARGUMENT);

  std::thread destroyer([&] { talos_rt_v1_context_destroy(context); });
  destroyer.join();

  // Cross-thread destruction atomically revokes the originating simulation
  // thread's binding. A fresh context can then activate VPI on this thread.
  EXPECT_EQ(vpi_handle_by_name(rootName, nullptr), nullptr);
  context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ContextCanOutliveItsVPIOwnerThread) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  std::array<talos_rt_status, 4> statuses{};
  std::thread owner([&] {
    statuses[0] =
        talos_rt_v1_context_create_for_design(&fixture.execution, &context);
    if (statuses[0] != TALOS_RT_OK)
      return;
    statuses[1] = talos_rt_v1_vpi_startup(context, nullptr, 0);
    statuses[2] = talos_rt_v1_vpi_end_compile(context);
    statuses[3] = talos_rt_v1_vpi_start_simulation(context);
    char rootName[] = "$root";
    EXPECT_NE(vpi_handle_by_name(rootName, nullptr), nullptr);
  });
  owner.join();
  EXPECT_EQ(statuses, (std::array<talos_rt_status, 4>{
                          TALOS_RT_OK, TALOS_RT_OK, TALOS_RT_OK, TALOS_RT_OK}));
  ASSERT_NE(context, nullptr);

  // The shared revocation slot remains valid after its thread-local owner has
  // exited, so destruction on this thread releases the complete VPI state.
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, OpaqueHandleTokenAllocationSaturatesWithoutWrapping) {
  const uintptr_t exhausted = std::numeric_limits<uintptr_t>::max();
  std::atomic<uintptr_t> next{exhausted - 1};
  uintptr_t token = 0;
  EXPECT_TRUE(talos::runtime::allocateVPIHandleToken(next, token));
  EXPECT_EQ(token, exhausted - 1);
  EXPECT_EQ(next.load(), exhausted);

  token = 17;
  EXPECT_FALSE(talos::runtime::allocateVPIHandleToken(next, token));
  EXPECT_EQ(token, 17u);
  EXPECT_EQ(next.load(), exhausted);
  EXPECT_FALSE(talos::runtime::allocateVPIHandleToken(next, token));
  EXPECT_EQ(next.load(), exhausted);
}

#if defined(TALOS_VPI_CALLBACK_TEST_MODULE)
TEST(VPI, LoadedStartupModuleEnforcesRestrictedPhaseAndRollsBackFailure) {
  void *module = dlopen(TALOS_VPI_CALLBACK_TEST_MODULE, RTLD_NOW | RTLD_LOCAL);
  ASSERT_NE(module, nullptr) << dlerror();
  using Reset = void (*)(int);
  using Query = int (*)(int);
  auto reset =
      reinterpret_cast<Reset>(dlsym(module, "talos_vpi_callback_test_reset"));
  auto query =
      reinterpret_cast<Query>(dlsym(module, "talos_vpi_callback_test_query"));
  ASSERT_NE(reset, nullptr);
  ASSERT_NE(query, nullptr);
  const char *modules[] = {TALOS_VPI_CALLBACK_TEST_MODULE};

  Fixture passiveFixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&passiveFixture.execution,
                                                  &context),
            TALOS_RT_OK);
  reset(0);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, modules, 1), TALOS_RT_OK);
  EXPECT_EQ(query(0), 1);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->vpiObservationDemand);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  EXPECT_FALSE(context->vpiObservationDemand);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  EXPECT_FALSE(context->vpiObservationDemand);
  talos_rt_v1_vpi_end_simulation(context);
  EXPECT_FALSE(context->vpiObservationDemand);
  EXPECT_EQ(query(1), 0);
  talos_rt_v1_context_destroy(context);

  Fixture activeFixture;
  ASSERT_EQ(
      talos_rt_v1_context_create_for_design(&activeFixture.execution, &context),
      TALOS_RT_OK);
  reset(1);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, modules, 1), TALOS_RT_OK);
  EXPECT_EQ(query(0), 1);
  EXPECT_EQ(query(2), 1);
  EXPECT_EQ(query(3), 1);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->vpiObservationDemand);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  EXPECT_EQ(query(1), 1);
  EXPECT_FALSE(context->vpiObservationDemand);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  EXPECT_FALSE(context->vpiObservationDemand);
  talos_rt_v1_vpi_end_simulation(context);
  EXPECT_FALSE(context->vpiObservationDemand);
  talos_rt_v1_context_destroy(context);

  Fixture systemTfFixture;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&systemTfFixture.execution,
                                                  &context),
            TALOS_RT_OK);
  reset(4);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, modules, 1), TALOS_RT_OK);
  EXPECT_EQ(query(0), 1);
  EXPECT_EQ(query(4), 1);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->vpiObservationDemand);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  vpiHandle systemTfIterator = vpi_iterate(vpiUserSystf, nullptr);
  ASSERT_NE(systemTfIterator, nullptr);
  vpiHandle systemTf = vpi_scan(systemTfIterator);
  ASSERT_NE(systemTf, nullptr);
  s_vpi_systf_data systemTfInfo{};
  vpi_get_systf_info(systemTf, &systemTfInfo);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(systemTfInfo.type, vpiSysTask);
  EXPECT_STREQ(systemTfInfo.tfname, "$startup_inspect");
  EXPECT_NE(systemTfInfo.calltf, nullptr);
  EXPECT_NE(systemTfInfo.user_data, nullptr);
  EXPECT_EQ(vpi_scan(systemTfIterator), nullptr);
  EXPECT_EQ(vpi_release_handle(systemTf), 1);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->vpiObservationDemand);
  talos_rt_v1_context_destroy(context);

  Fixture failingFixture;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&failingFixture.execution,
                                                  &context),
            TALOS_RT_OK);
  reset(2);
  EXPECT_EQ(talos_rt_v1_vpi_startup(context, modules, 1),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(context->vpiState, nullptr);
  EXPECT_EQ(query(0), 1);
  EXPECT_EQ(query(1), 0);
  // A failed module transaction leaves neither active state nor callbacks.
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  EXPECT_EQ(query(1), 0);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  talos_rt_v1_vpi_end_simulation(context);
  talos_rt_v1_context_destroy(context);

  Fixture throwingFixture;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&throwingFixture.execution,
                                                  &context),
            TALOS_RT_OK);
  reset(3);
  EXPECT_EQ(talos_rt_v1_vpi_startup(context, modules, 1),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(context->vpiState, nullptr);
  EXPECT_EQ(query(0), 1);
  // Exception rollback revokes the TLS binding, so activation can be retried.
  reset(0);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, modules, 1), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);

  EXPECT_EQ(dlclose(module), 0);
}
#endif

TEST(VPI, LifecycleCallbackDefersContextDestruction) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  VPIDestroyProbe probe{context};
  s_cb_data callback{};
  callback.reason = cbStartOfSimulation;
  callback.cb_rtn = destroyContextFromCallback;
  callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
  ASSERT_NE(vpi_register_cb(&callback), nullptr);
  EXPECT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  EXPECT_TRUE(probe.destroyReturned);
  EXPECT_TRUE(probe.vpiRemainedUsable);

  // The transaction destroys the context only after callback dispatch and the
  // lifecycle transition are finished, and revokes this thread's VPI binding.
  char rootName[] = "$root";
  EXPECT_EQ(vpi_handle_by_name(rootName, nullptr), nullptr);
}

TEST(VPI, LifecycleCallbackCannotDirectlyShutdownActiveVPI) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  VPIDestroyProbe probe{context};
  s_cb_data callback{};
  callback.reason = cbStartOfSimulation;
  callback.cb_rtn = shutdownVPIFromCallback;
  callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
  ASSERT_NE(vpi_register_cb(&callback), nullptr);
  EXPECT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  EXPECT_TRUE(probe.destroyReturned);
  EXPECT_TRUE(probe.vpiRemainedUsable);
  EXPECT_NE(context->vpiState, nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, CopiesAndDispatchesLifecycleCallbackData) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  VPILifecycleProbe probe;
  probe.mutateInvocation = true;
  s_vpi_time ignoredTime{};
  s_vpi_value ignoredValue{};
  s_cb_data registration{};
  registration.reason = cbStartOfSimulation;
  registration.cb_rtn = lifecycleProbeCallback;
  registration.obj = reinterpret_cast<vpiHandle>(uintptr_t{1});
  registration.time = &ignoredTime;
  registration.value = &ignoredValue;
  registration.index = 91;
  registration.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
  probe.registration = &registration;
  probe.self = vpi_register_cb(&registration);
  ASSERT_NE(probe.self, nullptr);
  EXPECT_EQ(vpi_get(vpiType, probe.self), vpiCallback);
  registration = {};

  s_cb_data copied{};
  vpi_get_cb_info(probe.self, &copied);
  EXPECT_EQ(copied.reason, cbStartOfSimulation);
  EXPECT_EQ(copied.cb_rtn, lifecycleProbeCallback);
  EXPECT_EQ(copied.user_data, reinterpret_cast<PLI_BYTE8 *>(&probe));
  EXPECT_EQ(copied.obj, nullptr);
  EXPECT_EQ(copied.time, nullptr);
  EXPECT_EQ(copied.value, nullptr);
  EXPECT_EQ(copied.index, 0);

  EXPECT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  EXPECT_EQ(probe.calls, 1);
  EXPECT_EQ(probe.lastReason, cbStartOfSimulation);
  EXPECT_NE(probe.invocation, probe.registration);
  EXPECT_TRUE(probe.actionFieldsWereNull);
  vpi_get_cb_info(probe.self, &copied);
  EXPECT_EQ(copied.reason, cbStartOfSimulation);
  EXPECT_EQ(copied.cb_rtn, lifecycleProbeCallback);
  EXPECT_EQ(copied.user_data, reinterpret_cast<PLI_BYTE8 *>(&probe));

  talos_rt_v1_vpi_end_simulation(context);
  EXPECT_EQ(probe.calls, 1);
  EXPECT_EQ(vpi_remove_cb(probe.self), 1);
  EXPECT_EQ(vpi_remove_cb(probe.self), 0);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, LifecycleCallbacksAreColdAndCanRegisterLaterPhases) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  SchedulePlanState scheduleState;
  std::vector<uint8_t> planValue((fixture.execution.state_bit_count + 7) / 8,
                                 0);
  std::vector<uint8_t> planUnknown(planValue.size(), 0);
  uint32_t specializationFast = 0;
  talos_rt_native_schedule_plan plan{};
  plan.size = sizeof(plan);
  plan.graph_layout_checksum = fixture.execution.checksum;
  plan.mutable_state = &scheduleState;
  plan.mutable_state_size = sizeof(scheduleState);
  plan.actor_capacity = scheduleState.actors.size();
  plan.flags = TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE |
               TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION;
  plan.state_value = planValue.data();
  plan.state_unknown = planUnknown.data();
  plan.state_bit_count = fixture.execution.state_bit_count;
  plan.specialization_fast = &specializationFast;
  plan.bind = planBind;
  plan.run = planRun;
  plan.fallback_snapshot = planSnapshot;
  ASSERT_EQ(talos_rt_v1_scheduler_install_aot(context, &plan), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->vpiObservationDemand);

  VPIRegistrationProbe probe;
  s_cb_data callback{};
  callback.reason = cbEndOfCompile;
  callback.cb_rtn = registerLaterLifecycleCallbacks;
  callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
  vpiHandle endCompile = vpi_register_cb(&callback);
  ASSERT_NE(endCompile, nullptr);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->vpiObservationDemand);

  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(probe.reasons, std::vector<int>({cbEndOfCompile}));
  ASSERT_NE(probe.start.self, nullptr);
  ASSERT_NE(probe.end.self, nullptr);
  EXPECT_FALSE(context->vpiObservationDemand);
  context->nativeScheduleRunning = true;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    refreshNativeStaticSpecializationFastUnlocked(context);
  }
  EXPECT_EQ(specializationFast, 1u);
  context->nativeScheduleRunning = false;
  specializationFast = 0;
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  EXPECT_EQ(probe.start.calls, 1);
  EXPECT_EQ(probe.start.lastReason, cbStartOfSimulation);
  EXPECT_TRUE(probe.start.actionFieldsWereNull);
  talos_rt_v1_vpi_end_simulation(context);
  EXPECT_EQ(probe.end.calls, 1);
  EXPECT_EQ(probe.end.lastReason, cbEndOfSimulation);
  EXPECT_TRUE(probe.end.actionFieldsWereNull);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  talos_rt_v1_vpi_shutdown(context);
  EXPECT_FALSE(context->vpiObservationDemand);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, RegistersQueriesAndIteratesSystemTasksAndFunctions) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);

  EXPECT_EQ(vpi_register_systf(nullptr), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  char invalidName[] = "$bad-name";
  s_vpi_systf_data invalid{};
  invalid.type = vpiSysTask;
  invalid.tfname = invalidName;
  EXPECT_EQ(vpi_register_systf(&invalid), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  char invalidFunctionName[] = "$bad_function";
  invalid = {};
  invalid.type = vpiSysFunc;
  invalid.tfname = invalidFunctionName;
  EXPECT_EQ(vpi_register_systf(&invalid), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  PLI_BYTE8 userData = 29;
  char taskName[] = "$inspect_29";
  s_vpi_systf_data task{};
  task.type = vpiSysTask;
  task.sysfunctype = 12345; // Ignored and canonicalized for a task.
  task.tfname = taskName;
  task.calltf = systemTfCall;
  task.compiletf = systemTfCompile;
  task.sizetf = systemTfSize; // Not applicable to tasks.
  task.user_data = &userData;
  vpiHandle taskHandle = vpi_register_systf(&task);
  ASSERT_NE(taskHandle, nullptr);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->vpiObservationDemand);

  char functionName[] = "$sized_function";
  s_vpi_systf_data function{};
  function.type = vpiSysFunc;
  function.sysfunctype = vpiSizedSignedFunc;
  function.tfname = functionName;
  function.calltf = systemTfCall;
  function.compiletf = systemTfCompile;
  function.sizetf = systemTfSize;
  function.user_data = &userData;
  vpiHandle functionHandle = vpi_register_systf(&function);
  ASSERT_NE(functionHandle, nullptr);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  EXPECT_EQ(vpi_get(vpiType, taskHandle), vpiUserSystf);
  EXPECT_EQ(vpi_register_systf(&function), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  taskName[1] = 'X';
  task = {};
  s_vpi_systf_data copied{};
  vpi_get_systf_info(taskHandle, &copied);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(copied.type, vpiSysTask);
  EXPECT_EQ(copied.sysfunctype, 0);
  EXPECT_STREQ(copied.tfname, "$inspect_29");
  EXPECT_EQ(copied.calltf, systemTfCall);
  EXPECT_EQ(copied.compiletf, systemTfCompile);
  EXPECT_EQ(copied.sizetf, nullptr);
  EXPECT_EQ(copied.user_data, &userData);

  copied = {};
  vpi_get_systf_info(functionHandle, &copied);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(copied.type, vpiSysFunc);
  EXPECT_EQ(copied.sysfunctype, vpiSizedSignedFunc);
  EXPECT_STREQ(copied.tfname, "$sized_function");
  EXPECT_EQ(copied.calltf, systemTfCall);
  EXPECT_EQ(copied.compiletf, systemTfCompile);
  EXPECT_EQ(copied.sizetf, systemTfSize);
  EXPECT_EQ(copied.user_data, &userData);

  vpi_get_systf_info(functionHandle, nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  char rootName[] = "$root";
  vpiHandle root = vpi_handle_by_name(rootName, nullptr);
  ASSERT_NE(root, nullptr);
  copied.type = -1;
  vpi_get_systf_info(root, &copied);
  EXPECT_EQ(copied.type, 0);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  vpiHandle iterator = vpi_iterate(vpiUserSystf, nullptr);
  ASSERT_NE(iterator, nullptr);
  EXPECT_EQ(vpi_get(vpiIteratorType, iterator), vpiUserSystf);
  vpiHandle scannedTask = vpi_scan(iterator);
  vpiHandle scannedFunction = vpi_scan(iterator);
  ASSERT_NE(scannedTask, nullptr);
  ASSERT_NE(scannedFunction, nullptr);
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  EXPECT_EQ(vpi_compare_objects(taskHandle, scannedTask), 1);
  EXPECT_EQ(vpi_compare_objects(functionHandle, scannedFunction), 1);
  copied = {};
  vpi_get_systf_info(scannedTask, &copied);
  EXPECT_STREQ(copied.tfname, "$inspect_29");

  EXPECT_EQ(vpi_release_handle(scannedFunction), 1);
  EXPECT_EQ(vpi_release_handle(scannedTask), 1);
  EXPECT_EQ(vpi_release_handle(functionHandle), 1);
  EXPECT_EQ(vpi_release_handle(taskHandle), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->vpiObservationDemand);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, CallbackRemovalAndDispatchMutationAreStable) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  VPILifecycleProbe duplicate;
  s_cb_data data{};
  EXPECT_EQ(vpi_register_cb(nullptr), nullptr);
  EXPECT_EQ(vpi_register_cb(&data), nullptr);
  data.reason = cbValueChange;
  data.cb_rtn = lifecycleProbeCallback;
  EXPECT_EQ(vpi_register_cb(&data), nullptr);
  data.reason = cbStartOfSimulation;
  data.user_data = reinterpret_cast<PLI_BYTE8 *>(&duplicate);
  vpiHandle first = vpi_register_cb(&data);
  vpiHandle second = vpi_register_cb(&data);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(vpi_get(vpiAllocScheme, second), vpiOtherScheme);
  EXPECT_EQ(vpi_compare_objects(first, second), 0);
  EXPECT_EQ(vpi_release_handle(first), 1);

  vpiHandle iterator = vpi_iterate(vpiCallback, nullptr);
  ASSERT_NE(iterator, nullptr);
  EXPECT_EQ(vpi_get(vpiIteratorType, iterator), vpiCallback);
  EXPECT_EQ(vpi_get(vpiAllocScheme, iterator), vpiOtherScheme);
  EXPECT_EQ(vpi_handle(vpiUse, iterator), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  vpiHandle firstEquivalent = nullptr;
  vpiHandle scanned = nullptr;
  while ((scanned = vpi_scan(iterator)) != nullptr) {
    if (!vpi_compare_objects(scanned, second))
      firstEquivalent = scanned;
  }
  ASSERT_NE(firstEquivalent, nullptr);

  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  // Duplicate registration is multiplicative, and releasing the first handle
  // does not remove its underlying registration.
  EXPECT_EQ(duplicate.calls, 2);
  EXPECT_EQ(vpi_remove_cb(firstEquivalent), 1);
  EXPECT_EQ(vpi_remove_cb(firstEquivalent), 0);
  EXPECT_EQ(vpi_remove_cb(second), 1);

  VPILifecycleProbe peerRemover;
  VPILifecycleProbe peer;
  VPILifecycleProbe selfRemover;
  VPILifecycleProbe nested;
  data.reason = cbEndOfSimulation;
  data.user_data = reinterpret_cast<PLI_BYTE8 *>(&peerRemover);
  peerRemover.self = vpi_register_cb(&data);
  data.user_data = reinterpret_cast<PLI_BYTE8 *>(&peer);
  peer.self = vpi_register_cb(&data);
  peerRemover.removePeer = true;
  peerRemover.peer = peer.self;
  data.user_data = reinterpret_cast<PLI_BYTE8 *>(&selfRemover);
  selfRemover.removeSelf = true;
  selfRemover.self = vpi_register_cb(&data);
  data.user_data = reinterpret_cast<PLI_BYTE8 *>(&nested);
  nested.registerSameReason = true;
  nested.self = vpi_register_cb(&data);
  ASSERT_NE(peerRemover.self, nullptr);
  ASSERT_NE(peer.self, nullptr);
  ASSERT_NE(selfRemover.self, nullptr);
  ASSERT_NE(nested.self, nullptr);

  talos_rt_v1_vpi_end_simulation(context);
  EXPECT_EQ(peerRemover.calls, 1);
  EXPECT_EQ(peer.calls, 0);
  EXPECT_EQ(selfRemover.calls, 1);
  EXPECT_EQ(nested.calls, 1);
  ASSERT_NE(nested.registered, nullptr);
  EXPECT_EQ(vpi_remove_cb(selfRemover.self), 0);
  char rootName[] = "$root";
  vpiHandle root = vpi_handle_by_name(rootName, nullptr);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(vpi_remove_cb(root), 0);
  EXPECT_EQ(vpi_release_handle(root), 1);
  EXPECT_EQ(vpi_remove_cb(peerRemover.self), 1);
  EXPECT_EQ(vpi_remove_cb(nested.self), 1);
  EXPECT_EQ(vpi_remove_cb(nested.registered), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, CallbackHandleReusePreservesRegistrationAndExpiresTokens) {
  // IEEE 1800-2023 38.38-38.39: handle release does not remove a callback.
  // Recycling private storage must never revive the released public token.
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  VPILifecycleProbe probe;
  s_cb_data data{};
  data.reason = cbEndOfSimulation;
  data.cb_rtn = lifecycleProbeCallback;
  data.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
  VPILifecycleProbe secondProbe;
  for (unsigned iteration = 0; iteration != 96; ++iteration) {
    data.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
    vpiHandle first = vpi_register_cb(&data);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(vpi_release_handle(first), 1);

    data.user_data = reinterpret_cast<PLI_BYTE8 *>(&secondProbe);
    vpiHandle second = vpi_register_cb(&data);
    ASSERT_NE(second, nullptr);
    EXPECT_NE(second, first);
    s_cb_data copied{};
    vpi_get_cb_info(second, &copied);
    EXPECT_EQ(copied.user_data, data.user_data);
    vpi_get_cb_info(first, &copied);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

    vpiHandle iterator = vpi_iterate(vpiCallback, nullptr);
    ASSERT_NE(iterator, nullptr);
    vpiHandle firstAlias = vpi_scan(iterator);
    vpiHandle secondAlias = vpi_scan(iterator);
    ASSERT_NE(firstAlias, nullptr);
    ASSERT_NE(secondAlias, nullptr);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_compare_objects(second, secondAlias), 1);
    EXPECT_EQ(vpi_remove_cb(firstAlias), 1);
    EXPECT_EQ(vpi_remove_cb(secondAlias), 1);
    EXPECT_EQ(vpi_remove_cb(second), 0);
  }
  talos_rt_v1_vpi_end_simulation(context);
  EXPECT_EQ(probe.calls, 0);
  EXPECT_EQ(secondProbe.calls, 0);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, EndOfSimulationCallbacksRemainColdUntilRemoved) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  VPILifecycleProbe firstProbe;
  VPILifecycleProbe secondProbe;
  s_cb_data callback{};
  callback.reason = cbEndOfSimulation;
  callback.cb_rtn = lifecycleProbeCallback;
  callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&firstProbe);
  vpiHandle first = vpi_register_cb(&callback);
  callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&secondProbe);
  vpiHandle second = vpi_register_cb(&callback);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_FALSE(context->vpiObservationDemand);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);

  EXPECT_EQ(vpi_remove_cb(first), 1);
  EXPECT_FALSE(context->vpiObservationDemand);
  EXPECT_EQ(vpi_remove_cb(second), 1);
  EXPECT_FALSE(context->vpiObservationDemand);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  talos_rt_v1_context_destroy(context);
}

// IEEE 1800-2023 37.2.2: a released handle is invalid, also once the runtime
// reuses its memory for a new handle. The released token was resolved (and so
// remembered by the handle table's cache) right before the release.
TEST(VPI, ReleasedHandleStaysInvalidAfterItsMemoryIsReused) {
  Fixture fixture;
  fixture.database = makeFixedPropertyDatabase(false);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char valueName[] = "$root.top.value";
  for (int round = 0; round != 3; ++round) {
    vpiHandle old = vpi_handle_by_name(valueName, nullptr);
    ASSERT_NE(old, nullptr);
    EXPECT_EQ(vpi_get(vpiType, old), vpiReg);
    EXPECT_EQ(vpi_release_handle(old), 1);
    vpiHandle fresh = vpi_handle_by_name(valueName, nullptr);
    ASSERT_NE(fresh, nullptr);
    EXPECT_NE(fresh, old);
    EXPECT_EQ(vpi_get(vpiType, old), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
    EXPECT_EQ(vpi_get_str(vpiName, old), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
    EXPECT_EQ(vpi_get(vpiType, fresh), vpiReg);
    EXPECT_EQ(vpi_release_handle(fresh), 1);
  }
  // An exhausted iterator is freed by vpi_scan itself (38.38), by token.
  char rootName[] = "$root";
  vpiHandle root = vpi_handle_by_name(rootName, nullptr);
  ASSERT_NE(root, nullptr);
  vpiHandle exhausted = vpi_iterate(vpiReg, root);
  ASSERT_NE(exhausted, nullptr);
  vpiHandle item = vpi_scan(exhausted);
  ASSERT_NE(item, nullptr);
  EXPECT_EQ(vpi_scan(exhausted), nullptr);
  vpiHandle live = vpi_iterate(vpiReg, root);
  ASSERT_NE(live, nullptr);
  EXPECT_EQ(vpi_scan(exhausted), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(live), 1);
  talos_rt_v1_vpi_shutdown(context);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, TraversesReflectionAndTracksHandleState) {
  Fixture fixture;
  fixture.database = makeFixedPropertyDatabase(false);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char rootName[] = "$root";
  char valueName[] = "value";
  char absoluteName[] = "$root.top.value";
  vpiHandle root = vpi_handle_by_name(rootName, nullptr);
  ASSERT_NE(root, nullptr);
  vpiHandle value = vpi_handle_by_name(valueName, root);
  ASSERT_NE(value, nullptr);
  vpiHandle absolute = vpi_handle_by_name(absoluteName, root);
  ASSERT_NE(absolute, nullptr);
  vpiHandle scope = vpi_handle(vpiScope, value);
  ASSERT_NE(scope, nullptr);

  EXPECT_EQ(vpi_get(vpiType, root), vpiModule);
  EXPECT_STREQ(vpi_get_str(vpiType, root), "vpiModule");
  EXPECT_EQ(vpi_get(vpiIsProtected, root), 0);
  EXPECT_EQ(vpi_get(vpiSize, root), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_STREQ(vpi_get_str(vpiName, root), "top");
  EXPECT_EQ(vpi_get64(vpiType, value), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_EQ(vpi_get(vpiType, value), vpiReg);
  EXPECT_STREQ(vpi_get_str(vpiType, value), "vpiReg");
  EXPECT_EQ(vpi_get(vpiIsProtected, value), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_get64(vpiObjId, value), vpiUndefined);
  s_vpi_error_info propertyError{};
  EXPECT_EQ(vpi_chk_error(&propertyError), vpiNotice);
  EXPECT_STREQ(propertyError.message,
               "property is not defined for this VPI object");
  EXPECT_EQ(vpi_get(vpiType, value), vpiReg);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_get(vpiSize, value), 65);
  EXPECT_STREQ(vpi_get_str(vpiName, value), "value");
  EXPECT_STREQ(vpi_get_str(vpiFullName, value), "top.value");
  EXPECT_STREQ(vpi_get_str(vpiFile, value), "test.sv");
  EXPECT_EQ(vpi_get(vpiLineNo, value), 7);
  const char *definitionFile = vpi_get_str(vpiDefFile, root);
  EXPECT_STREQ(definitionFile, "logic");
  EXPECT_NE(definitionFile,
            reinterpret_cast<const char *>(fixture.database.data() + 430));
  EXPECT_EQ(vpi_get(vpiDefLineNo, root), 29);
  EXPECT_EQ(vpi_compare_objects(value, absolute), 1);
  EXPECT_EQ(vpi_compare_objects(root, scope), 1);

  vpiHandle iterator = vpi_iterate(vpiReg, root);
  ASSERT_NE(iterator, nullptr);
  EXPECT_EQ(vpi_get(vpiType, iterator), vpiIterator);
  EXPECT_STREQ(vpi_get_str(vpiType, iterator), "vpiIterator");
  EXPECT_EQ(vpi_get(vpiIsProtected, iterator), 0);
  vpiHandle iteratorUse = vpi_handle(vpiUse, iterator);
  ASSERT_NE(iteratorUse, nullptr);
  EXPECT_EQ(vpi_compare_objects(iteratorUse, root), 1);
  EXPECT_EQ(vpi_release_handle(iteratorUse), 1);
  EXPECT_EQ(vpi_handle(vpiScope, iterator), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_get_str(vpiName, iterator), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  vpiHandle scanned = vpi_scan(iterator);
  ASSERT_NE(scanned, nullptr);
  EXPECT_EQ(vpi_compare_objects(value, scanned), 1);
  EXPECT_EQ(vpi_scan(iterator), nullptr);

  int userData = 42;
  EXPECT_EQ(vpi_put_userdata(value, &userData), 1);
  EXPECT_EQ(vpi_get_userdata(value), &userData);
  EXPECT_EQ(vpi_get(999, value), vpiUndefined);
  s_vpi_error_info error{};
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  EXPECT_STREQ(error.product, "talos");
  EXPECT_STREQ(error.code, "TALOS_VPI");
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);

  EXPECT_EQ(vpi_release_handle(scanned), 1);
  EXPECT_EQ(vpi_release_handle(scanned), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_free_object(absolute), 1);
  EXPECT_EQ(vpi_release_handle(scope), 1);
  EXPECT_EQ(vpi_release_handle(value), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReadsImmutableScopeIdentityPropertiesFromSparseImage) {
  Fixture fixture;
  fixture.database = makeScopeIdentityPropertyDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  char name[] = "top";
  vpiHandle module = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(module, nullptr);
  EXPECT_EQ(vpi_get(vpiTopModule, module), 1);
  EXPECT_EQ(vpi_get(vpiCellInstance, module), 1);
  EXPECT_STREQ(vpi_get_str(vpiDefName, module), "top");
  EXPECT_EQ(vpi_get(vpiAutomatic, module), 1);
  EXPECT_EQ(vpi_get(vpiTop, module), 1);
  EXPECT_EQ(vpi_get(vpiUnit, module), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  char valueName[] = "top.value";
  vpiHandle value = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(value, nullptr);
  // Persistent design storage has static lifetime. This remains a derived
  // query because the same VPI variable kind can also represent an automatic
  // frame local or a dynamic class property.
  EXPECT_EQ(vpi_get(vpiAutomatic, value), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(value), 1);
  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReadsAutomaticNamedEventFromSparseImage) {
  Fixture fixture;
  fixture.database = makeAutomaticNamedEventDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle event = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(event, nullptr);
  EXPECT_EQ(vpi_get(vpiType, event), vpiNamedEvent);
  EXPECT_EQ(vpi_get(vpiAutomatic, event), 1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(event), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReadsDefinitionInvariantPropertiesThroughInstanceBinding) {
  Fixture fixture;
  fixture.database = makeDefinitionPropertyDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  char name[] = "top";
  vpiHandle module = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(module, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiDefName, module), "top.value");
  EXPECT_STREQ(vpi_get_str(vpiDefFile, module), "test.sv");
  EXPECT_EQ(vpi_get(vpiDefLineNo, module), 29);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, RejectsMalformedDefinitionBindings) {
  auto rejected = [](auto damage) {
    Fixture fixture;
    fixture.database = makeDefinitionPropertyDatabase();
    const uint32_t directoryOffset = get32(fixture.database, 12);
    const uint64_t definitionOffset =
        get64(fixture.database, directoryOffset + 176);
    const uint64_t bindingOffset =
        get64(fixture.database, directoryOffset + 192);
    damage(fixture.database, directoryOffset, definitionOffset, bindingOffset);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  };

  rejected([](auto &bytes, uint32_t, uint64_t definition, uint64_t) {
    put16(bytes, definition, vpiInterface); // Disagrees with bound scope.
  });
  rejected([](auto &bytes, uint32_t, uint64_t, uint64_t binding) {
    put32(bytes, binding, uint32_t{1} << 30); // Object, not scope.
  });
  rejected([](auto &bytes, uint32_t, uint64_t, uint64_t binding) {
    put32(bytes, binding, 1); // Scope index out of bounds.
  });
  rejected([](auto &bytes, uint32_t, uint64_t, uint64_t binding) {
    put32(bytes, binding + 4, 1); // Definition index out of bounds.
  });
  rejected([](auto &bytes, uint32_t, uint64_t definition, uint64_t) {
    put32(bytes, definition + 4, 0); // Missing required definition name.
  });
  rejected([](auto &bytes, uint32_t, uint64_t definition, uint64_t) {
    put32(bytes, definition + 4, 99); // Definition name outside string pool.
  });
  rejected([](auto &bytes, uint32_t, uint64_t definition, uint64_t) {
    put32(bytes, definition + 8, 0); // A line requires a source file.
  });
  rejected([](auto &bytes, uint32_t, uint64_t definition, uint64_t) {
    put32(bytes, definition + 12, uint32_t{INT32_MAX} + 1);
  });
  rejected([](auto &bytes, uint32_t directory, uint64_t, uint64_t) {
    const uint64_t property = bytes.size();
    bytes.resize(bytes.size() + 16, 0);
    put64(bytes, 24, bytes.size());
    put64(bytes, directory + 112, property);
    put64(bytes, directory + 120, 1);
    put32(bytes, property, 0); // The bound scope source.
    put16(bytes, property + 4, vpiDefLineNo);
    put16(bytes, property + 6, 1); // Integer property.
    put64(bytes, property + 8, 29);
  });
  rejected([](auto &bytes, uint32_t directory, uint64_t, uint64_t) {
    put64(bytes, directory + 200, 0); // Serialized definition is unbound.
  });
  rejected([](auto &bytes, uint32_t directory, uint64_t, uint64_t binding) {
    bytes.resize(bytes.size() + talos::reflection::DefinitionBindingLayout.size,
                 0);
    put64(bytes, 24, bytes.size());
    put64(bytes, directory + 200, 2);
    std::memcpy(bytes.data() + binding +
                    talos::reflection::DefinitionBindingLayout.size,
                bytes.data() + binding,
                talos::reflection::DefinitionBindingLayout.size);
  });
}

TEST(VPI, ReadsGeneratedNetPropertiesAndInheritsThemThroughSelections) {
  struct NetTypeCase {
    uint32_t value;
    const char *name;
  };
  for (const NetTypeCase &testCase : {
           NetTypeCase{vpiWire, "vpiWire"},
           NetTypeCase{vpiWand, "vpiWand"},
           NetTypeCase{vpiWor, "vpiWor"},
           NetTypeCase{vpiTri, "vpiTri"},
           NetTypeCase{vpiTri0, "vpiTri0"},
           NetTypeCase{vpiTri1, "vpiTri1"},
           NetTypeCase{vpiTriReg, "vpiTriReg"},
           NetTypeCase{vpiTriAnd, "vpiTriAnd"},
           NetTypeCase{vpiTriOr, "vpiTriOr"},
           NetTypeCase{vpiSupply1, "vpiSupply1"},
           NetTypeCase{vpiSupply0, "vpiSupply0"},
           NetTypeCase{vpiUwire, "vpiUwire"},
       }) {
    SCOPED_TRACE(testCase.name);
    Fixture fixture;
    fixture.database = makeVPINetPropertyDatabase(testCase.value);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle root = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(root, nullptr);
    vpiHandle element = vpi_handle_by_index(root, 0);
    ASSERT_NE(element, nullptr);
    vpiHandle bit = vpi_handle_by_index(element, 7);
    ASSERT_NE(bit, nullptr);
    EXPECT_EQ(vpi_get(vpiType, root), vpiNetArray);
    EXPECT_EQ(vpi_get(vpiType, element), vpiNet);
    EXPECT_EQ(vpi_get(vpiType, bit), vpiNetBit);
    for (vpiHandle handle : {root, element, bit}) {
      EXPECT_EQ(vpi_get(vpiNetType, handle), testCase.value);
      EXPECT_STREQ(vpi_get_str(vpiNetType, handle), testCase.name);
      EXPECT_EQ(vpi_get(vpiResolvedNetType, handle), testCase.value);
      EXPECT_STREQ(vpi_get_str(vpiResolvedNetType, handle), testCase.name);
      EXPECT_EQ(vpi_get(vpiChargeStrength, handle), 0);
      EXPECT_EQ(vpi_get(vpiExplicitScalared, handle), 0);
      EXPECT_EQ(vpi_get(vpiExplicitVectored, handle), 0);
      EXPECT_EQ(vpi_get(vpiExpanded, handle), 0);
      EXPECT_EQ(vpi_get(vpiImplicitDecl, handle), 0);
      EXPECT_EQ(vpi_get(vpiNetDeclAssign, handle), 0);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
    }
    EXPECT_EQ(vpi_release_handle(bit), 1);
    EXPECT_EQ(vpi_release_handle(element), 1);
    EXPECT_EQ(vpi_release_handle(root), 1);
    talos_rt_v1_context_destroy(context);
  }

  for (uint32_t charge : {uint32_t{vpiSmallCharge}, uint32_t{vpiMediumCharge},
                          uint32_t{vpiLargeCharge}}) {
    SCOPED_TRACE(charge);
    Fixture fixture;
    const bool exerciseFlags = charge == vpiSmallCharge;
    fixture.database = makeVPINetPropertyDatabase(
        vpiTriReg, exerciseFlags, false, exerciseFlags, exerciseFlags, charge);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle net = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(net, nullptr);
    EXPECT_EQ(vpi_get(vpiExplicitScalared, net), exerciseFlags);
    EXPECT_EQ(vpi_get(vpiExplicitVectored, net), 0);
    EXPECT_EQ(vpi_get(vpiExpanded, net), exerciseFlags);
    EXPECT_EQ(vpi_get(vpiImplicitDecl, net), exerciseFlags);
    EXPECT_EQ(vpi_get(vpiNetDeclAssign, net), exerciseFlags);
    if (exerciseFlags) {
      EXPECT_EQ(vpi_get(vpiStrength0, net), vpiStrongDrive);
      EXPECT_EQ(vpi_get(vpiStrength1, net), vpiStrongDrive);
    } else {
      EXPECT_EQ(vpi_get(vpiStrength0, net), vpiUndefined);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
      EXPECT_EQ(vpi_get(vpiStrength1, net), vpiUndefined);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    }
    EXPECT_EQ(vpi_get(vpiChargeStrength, net), charge);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(net), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, ReadsResolvedNetTypeAtExactIndexedSelectionGranularity) {
  Fixture fixture;
  fixture.database = makeVPINetPropertyDatabase(
      vpiWire, false, false, false, false, 0, false, vpiNetArray, std::nullopt,
      std::nullopt,
      std::vector<ResolvedNetRunSpec>{{vpiWire, 0, 4}, {vpiWand, 4, 4}});
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(vpi_get(vpiResolvedNetType, root), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_EQ(vpi_get_str(vpiResolvedNetType, root), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  vpiHandle element0 = vpi_handle_by_index(root, 0);
  vpiHandle element1 = vpi_handle_by_index(root, 1);
  ASSERT_NE(element0, nullptr);
  ASSERT_NE(element1, nullptr);
  EXPECT_EQ(vpi_get(vpiResolvedNetType, element0), vpiWire);
  EXPECT_STREQ(vpi_get_str(vpiResolvedNetType, element0), "vpiWire");
  EXPECT_EQ(vpi_get(vpiResolvedNetType, element1), vpiWand);
  EXPECT_STREQ(vpi_get_str(vpiResolvedNetType, element1), "vpiWand");

  vpiHandle bit = vpi_handle_by_index(element1, 7);
  ASSERT_NE(bit, nullptr);
  EXPECT_EQ(vpi_get(vpiResolvedNetType, bit), vpiWand);
  EXPECT_STREQ(vpi_get_str(vpiResolvedNetType, bit), "vpiWand");
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(bit), 1);
  EXPECT_EQ(vpi_release_handle(element1), 1);
  EXPECT_EQ(vpi_release_handle(element0), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReadsImmutableNetDelaysAtExactSelectionGranularity) {
  Fixture fixture;
  fixture.database = makeVPINetPropertyDatabase(
      vpiTriReg, false, false, false, false, 0, false, vpiNetArray,
      std::nullopt, std::nullopt, std::vector<ResolvedNetRunSpec>{},
      std::vector<NetDelayRunSpec>{{4, 4, 17, 19, -1}});
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  static constexpr char rootName[] = "$root";
  static constexpr char topName[] = "top";
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, rootName, sizeof(rootName) - 1, -12, -12, 0},
      {1, 0, topName, sizeof(topName) - 1, -9, -12, 0},
  };
  fixture.execution.dpi_scopes = scopes;
  fixture.execution.dpi_scope_count = std::size(scopes);
  fixture.execution.dpi_time_precision = -12;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  s_vpi_time wholeTime[3]{};
  s_vpi_delay whole{wholeTime, 3, vpiSimTime, 0, 0, 0};
  vpi_get_delays(root, &whole);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  vpiHandle first = vpi_handle_by_index(root, 0);
  vpiHandle second = vpi_handle_by_index(root, 1);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);

  s_vpi_time firstTimes[3]{};
  s_vpi_delay firstDelay{firstTimes, 3, vpiSimTime, 0, 0, 0};
  vpi_get_delays(first, &firstDelay);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (size_t index = 0; index != 3; ++index) {
    EXPECT_EQ(firstTimes[index].type, vpiSimTime);
    EXPECT_EQ(firstTimes[index].high, 0u);
  }
  EXPECT_EQ(firstTimes[0].low, 0u);
  EXPECT_EQ(firstTimes[1].low, 0u);
  EXPECT_EQ(firstTimes[2].low, 0u);

  s_vpi_time expanded[18]{};
  s_vpi_delay expandedDelay{expanded, 2, vpiScaledRealTime, 1, 0, 1};
  vpi_get_delays(second, &expandedDelay);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (size_t index = 0; index != 9; ++index) {
    EXPECT_EQ(expanded[index].type, vpiScaledRealTime);
    EXPECT_DOUBLE_EQ(expanded[index].real, 0.017);
  }
  for (size_t index = 9; index != 18; ++index) {
    EXPECT_EQ(expanded[index].type, vpiScaledRealTime);
    EXPECT_DOUBLE_EQ(expanded[index].real, 0.019);
  }

  s_vpi_time retained[3]{};
  s_vpi_delay retainedDelay{retained, 3, vpiSimTime, 0, 0, 0};
  vpi_get_delays(second, &retainedDelay);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(retained[2].high, UINT32_MAX);
  EXPECT_EQ(retained[2].low, UINT32_MAX);

  s_vpi_time suppressed[1]{{vpiSimTime, 1, 2, 3.0}};
  s_vpi_delay suppressDelay{suppressed, 1, vpiSuppressTime, 0, 0, 0};
  vpi_get_delays(second, &suppressDelay);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(suppressed[0].type, vpiSuppressTime);
  EXPECT_EQ(suppressed[0].high, 0u);
  EXPECT_EQ(suppressed[0].low, 0u);
  EXPECT_EQ(suppressed[0].real, 0.0);

  s_vpi_delay invalid{suppressed, 0, vpiSimTime, 0, 0, 0};
  vpi_get_delays(second, &invalid);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  invalid.no_of_delays = 4;
  vpi_get_delays(second, &invalid);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  invalid.no_of_delays = 1;
  invalid.time_type = 12345;
  vpi_get_delays(second, &invalid);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  invalid.time_type = vpiSimTime;
  invalid.da = nullptr;
  vpi_get_delays(second, &invalid);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  vpi_get_delays(second, nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_EQ(vpi_release_handle(second), 1);
  EXPECT_EQ(vpi_release_handle(first), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReadsExplicitAndDefaultNetDeclarationAssignmentStrengths) {
  for (const auto &[strength0, strength1] : {
           std::pair<uint32_t, uint32_t>{vpiStrongDrive, vpiStrongDrive},
           {vpiSupplyDrive, vpiPullDrive},
           {vpiWeakDrive, vpiHiZ},
       }) {
    SCOPED_TRACE(strength0);
    SCOPED_TRACE(strength1);
    Fixture fixture;
    fixture.database =
        makeVPINetPropertyDatabase(vpiWire, false, false, false, true, 0, false,
                                   vpiNetArray, strength0, strength1);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle root = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(root, nullptr);
    vpiHandle element = vpi_handle_by_index(root, 0);
    ASSERT_NE(element, nullptr);
    for (vpiHandle handle : {root, element}) {
      EXPECT_EQ(vpi_get(vpiStrength0, handle), strength0);
      EXPECT_EQ(vpi_get(vpiStrength1, handle), strength1);
    }
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(element), 1);
    EXPECT_EQ(vpi_release_handle(root), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, NetTypeIsUnavailableForUnmappedInterconnectWithoutInventingWire) {
  Fixture fixture;
  fixture.database = makeVPINetPropertyDatabase(
      std::nullopt, false, true, false, false, 0, false, vpiInterconnectArray);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle net = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(net, nullptr);
  EXPECT_EQ(vpi_get(vpiNetType, net), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_EQ(vpi_get_str(vpiNetType, net), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_EQ(vpi_get(vpiExplicitVectored, net), 1);
  EXPECT_EQ(vpi_get(vpiChargeStrength, net), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(net), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ProtectedNetPropertiesAreDenied) {
  Fixture fixture;
  fixture.database =
      makeVPINetPropertyDatabase(vpiWire, false, false, false, false, 0, true);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle net = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(net, nullptr);
  EXPECT_EQ(vpi_get(vpiIsProtected, net), 1);
  EXPECT_EQ(vpi_get(vpiNetType, net), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get_str(vpiNetType, net), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get(vpiResolvedNetType, net), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get_str(vpiResolvedNetType, net), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get(vpiChargeStrength, net), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get(vpiStrength0, net), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get(vpiStrength1, net), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  // Protection is checked before the sparse false/default path.
  EXPECT_EQ(vpi_get(vpiExplicitScalared, net), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(net), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, RejectsNetPropertiesOutsideGeneratedIntegerDomains) {
  for (const auto &[selector, invalidValue] :
       {std::pair<uint16_t, uint64_t>{vpiNetType, vpiNone},
        std::pair<uint16_t, uint64_t>{vpiChargeStrength, 3},
        std::pair<uint16_t, uint64_t>{vpiStrength0, 3},
        std::pair<uint16_t, uint64_t>{vpiStrength1, 3}}) {
    SCOPED_TRACE(selector);
    Fixture fixture;
    fixture.database = makeVPINetPropertyDatabase(vpiWire, false, false, false,
                                                  selector == vpiStrength0 ||
                                                      selector == vpiStrength1);
    const uint32_t directoryOffset =
        static_cast<uint32_t>(fixture.database[12]) |
        (static_cast<uint32_t>(fixture.database[13]) << 8) |
        (static_cast<uint32_t>(fixture.database[14]) << 16) |
        (static_cast<uint32_t>(fixture.database[15]) << 24);
    const uint64_t propertyOffset =
        get64(fixture.database, directoryOffset + 112);
    const uint64_t propertyCount =
        get64(fixture.database, directoryOffset + 120);
    bool found = false;
    for (uint64_t index = 0; index != propertyCount; ++index) {
      uint64_t offset = propertyOffset + index * 16;
      uint16_t candidate = static_cast<uint16_t>(fixture.database[offset + 4]) |
                           static_cast<uint16_t>(fixture.database[offset + 5])
                               << 8;
      if (candidate != selector)
        continue;
      put64(fixture.database, offset + 8, invalidValue);
      found = true;
      break;
    }
    ASSERT_TRUE(found);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    EXPECT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_INVALID_DESIGN);
    EXPECT_EQ(context, nullptr);
  }
}

TEST(DesignDatabase, RejectsMalformedResolvedNetRunImages) {
  auto expectInvalid = [](std::vector<uint8_t> database) {
    put64(database, 24, database.size());
    put64(database, 32, imageChecksum(database));
    Fixture fixture;
    fixture.database = std::move(database);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    EXPECT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_INVALID_DESIGN);
    EXPECT_EQ(context, nullptr);
  };
  auto locations = [](const std::vector<uint8_t> &database) {
    uint32_t directory = get32(database, 12);
    return std::pair<uint64_t, uint64_t>{get64(database, directory + 128),
                                         directory};
  };

  {
    auto database = makeVPINetPropertyDatabase(vpiWire);
    auto [run, directory] = locations(database);
    (void)directory;
    put32(database, run, 1); // Out-of-range object index.
    expectInvalid(std::move(database));
  }
  {
    auto database = makeVPINetPropertyDatabase(vpiWire);
    auto [run, directory] = locations(database);
    (void)directory;
    uint64_t objectOffset = get64(database, 64);
    uint32_t packedKind = get32(database, objectOffset);
    put32(database, objectOffset,
          (packedKind & UINT32_C(0xffff0000)) | TALOS_RT_DESIGN_RECORD_STORAGE);
    expectInvalid(std::move(database));
  }
  for (const auto &[fieldOffset, value] : {
           std::pair<uint64_t, uint64_t>{4, vpiNone},
           {16, 0},
           {8, 8},
           {8, UINT64_MAX},
       }) {
    auto database = makeVPINetPropertyDatabase(vpiWire);
    auto [run, directory] = locations(database);
    (void)directory;
    if (fieldOffset == 4)
      put32(database, run + fieldOffset, static_cast<uint32_t>(value));
    else
      put64(database, run + fieldOffset, value);
    expectInvalid(std::move(database));
  }
  for (const std::vector<ResolvedNetRunSpec> &runs : {
           std::vector<ResolvedNetRunSpec>{{vpiWire, 2, 4}, {vpiWand, 0, 2}},
           std::vector<ResolvedNetRunSpec>{{vpiWire, 0, 5}, {vpiWand, 4, 4}},
           std::vector<ResolvedNetRunSpec>{{vpiWire, 0, 4}, {vpiWire, 4, 4}},
       }) {
    expectInvalid(makeVPINetPropertyDatabase(vpiWire, false, false, false,
                                             false, 0, false, vpiNetArray,
                                             std::nullopt, std::nullopt, runs));
  }
  {
    auto database = makeVPINetPropertyDatabase(vpiWire);
    auto [run, directory] = locations(database);
    (void)run;
    put64(database, directory + 128, database.size() + 1);
    expectInvalid(std::move(database));
  }
  {
    auto database = makeVPINetPropertyDatabase(vpiWire);
    auto [run, directory] = locations(database);
    (void)run;
    put64(database, directory + 136, UINT64_MAX);
    expectInvalid(std::move(database));
  }
  {
    auto database = makeVPINetPropertyDatabase(vpiWire);
    auto [run, directory] = locations(database);
    database.resize(run + 23);
    expectInvalid(std::move(database));
  }
}

TEST(DesignDatabase, RejectsMalformedNetDelayRunImages) {
  auto make = [](std::vector<NetDelayRunSpec> runs) {
    return makeVPINetPropertyDatabase(
        vpiWire, false, false, false, false, 0, false, vpiNetArray,
        std::nullopt, std::nullopt, std::vector<ResolvedNetRunSpec>{},
        std::move(runs));
  };
  auto expectInvalid = [](std::vector<uint8_t> database) {
    put64(database, 24, database.size());
    put64(database, 32, imageChecksum(database));
    Fixture fixture;
    fixture.database = std::move(database);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    EXPECT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_INVALID_DESIGN);
    EXPECT_EQ(context, nullptr);
  };
  auto locations = [](const std::vector<uint8_t> &database) {
    uint32_t directory = get32(database, 12);
    return std::pair<uint64_t, uint64_t>{get64(database, directory + 144),
                                         directory};
  };

  for (const auto &[fieldOffset, value] : {
           std::pair<uint64_t, uint64_t>{0, 1},
           {4, 1},
           {8, 8},
           {16, 0},
           {24, UINT64_MAX},
           {32, UINT64_MAX},
           {40, UINT64_MAX - 1},
       }) {
    auto database = make({{0, 8, 7, 11, 13}});
    auto [run, directory] = locations(database);
    (void)directory;
    if (fieldOffset <= 4)
      put32(database, run + fieldOffset, static_cast<uint32_t>(value));
    else
      put64(database, run + fieldOffset, value);
    expectInvalid(std::move(database));
  }
  for (const std::vector<NetDelayRunSpec> &runs : {
           std::vector<NetDelayRunSpec>{{0, 8, 0, 0, 0}},
           std::vector<NetDelayRunSpec>{{2, 4, 1, 2, 3}, {0, 2, 4, 5, 6}},
           std::vector<NetDelayRunSpec>{{0, 5, 1, 2, 3}, {4, 4, 4, 5, 6}},
           std::vector<NetDelayRunSpec>{{0, 4, 1, 2, 3}, {4, 4, 1, 2, 3}},
       })
    expectInvalid(make(runs));
  {
    auto database = make({{0, 8, 7, 11, 13}});
    auto [run, directory] = locations(database);
    (void)run;
    put64(database, directory + 144, database.size() + 1);
    expectInvalid(std::move(database));
  }
  {
    auto database = make({{0, 8, 7, 11, 13}});
    auto [run, directory] = locations(database);
    (void)run;
    put64(database, directory + 152, UINT64_MAX);
    expectInvalid(std::move(database));
  }
  {
    auto database = make({{0, 8, 7, 11, 13}});
    auto [run, directory] = locations(database);
    database.resize(run + 47);
    expectInvalid(std::move(database));
  }
}

TEST(VPI, PriorityZeroReadPropertiesFollowGeneratedApplicability) {
  Fixture fixture;
  fixture.database = makeFixedPropertyDatabase(false);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  const auto *compatibility =
      talos::reflection::findVPIProperty(0, vpiCompatibilityMode);
  ASSERT_NE(compatibility, nullptr);
  EXPECT_EQ(compatibility->valueKind,
            talos::reflection::VPIPropertyValueKind::Integer);
  EXPECT_EQ(vpi_get(vpiCompatibilityMode, nullptr), vpiMode1800v2009);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_get(vpiSize, nullptr), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get(vpiCompatibilityMode, nullptr), vpiMode1800v2009);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  char rootName[] = "$root";
  char valueName[] = "value";
  vpiHandle root = vpi_handle_by_name(rootName, nullptr);
  vpiHandle value = vpi_handle_by_name(valueName, root);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(value, nullptr);
  vpiHandle iterator = vpi_iterate(vpiReg, root);
  ASSERT_NE(iterator, nullptr);

  struct PropertyCase {
    vpiHandle handle;
    PLI_INT32 exactType;
    PLI_INT32 property;
    PLI_INT32 expected;
  };
  // This is the deliberately narrow Priority-0 runtime oracle. Every row is
  // first checked against the generated catalog, then exercised through the
  // public API so catalog growth cannot silently turn a handler into a stub.
  const PropertyCase cases[] = {
      {root, vpiModule, vpiAllocScheme, vpiOtherScheme},
      {root, vpiModule, vpiProtected, 0},
      {value, vpiReg, vpiAllocScheme, vpiOtherScheme},
      {value, vpiReg, vpiValid, 1},
      {iterator, vpiIterator, vpiAllocScheme, vpiOtherScheme},
      {iterator, vpiIterator, vpiIteratorType, vpiReg},
  };
  for (const PropertyCase &item : cases) {
    const auto *descriptor =
        talos::reflection::findVPIProperty(item.exactType, item.property);
    ASSERT_NE(descriptor, nullptr) << item.exactType << ":" << item.property;
    EXPECT_NE(descriptor->realization,
              talos::reflection::VPIPropertyRealization::FixedImage);
    EXPECT_EQ(vpi_get(item.property, item.handle), item.expected)
        << descriptor->apiName;
    EXPECT_EQ(vpi_chk_error(nullptr), 0) << descriptor->apiName;
  }

  EXPECT_EQ(vpi_release_handle(iterator), 1);
  EXPECT_EQ(vpi_release_handle(value), 1);
  EXPECT_EQ(vpi_get(vpiValid, value), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, LegacyProtectedPropertyDefaultsFalseAndFailsClosed) {
  Fixture fixture;
  fixture.database = makeProtectedScopeDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  char rootName[] = "$root";
  vpiHandle root = vpi_handle_by_name(rootName, nullptr);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(vpi_get(vpiIsProtected, root), 1);
  EXPECT_EQ(vpi_get(vpiProtected, root), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, StringVariableSizeReadsTheManagedStringLength) {
  Fixture fixture;
  fixture.database = makeManagedScalarDatabase(vpiStringVar);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  const auto *sizeProperty =
      talos::reflection::findVPIProperty(vpiStringVar, vpiSize);
  ASSERT_NE(sizeProperty, nullptr);
  EXPECT_EQ(sizeProperty->realization,
            talos::reflection::VPIPropertyRealization::Runtime);
  char name[] = "top.value";
  vpiHandle stringVariable = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(stringVariable, nullptr);
  EXPECT_EQ(vpi_get(vpiType, stringVariable), vpiStringVar);
  EXPECT_EQ(vpi_get(vpiSize, stringVariable), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  auto expectString = [&](const char *expected, size_t size) {
    s_vpi_value read{};
    read.format = vpiStringVal;
    vpi_get_value(stringVariable, &read);
    ASSERT_NE(read.value.str, nullptr);
    EXPECT_EQ(std::memcmp(read.value.str, expected, size), 0);
    EXPECT_EQ(read.value.str[size], '\0');
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
  };

  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                      reinterpret_cast<const uint8_t *>(name),
                                      std::strlen(name), &cursor),
            TALOS_RT_OK);
  auto storeString = [&](const char *bytes, uint64_t size) {
    talos_rt_string_v1 string = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_string_create(nullptr, bytes, size, &string),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &string, nullptr, 64),
              TALOS_RT_OK);
  };
  storeString("hello", 5);
  EXPECT_EQ(vpi_get(vpiSize, stringVariable), 5);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  expectString("hello", 5); // SSO representation.
  const char embeddedNull[] = {'A', '\0', 'B'};
  storeString(embeddedNull, sizeof(embeddedNull));
  EXPECT_EQ(vpi_get(vpiSize, stringVariable), 3);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  expectString(embeddedNull, sizeof(embeddedNull));

  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  talos_rt_string_v1 heapString = 0;
  constexpr char heapText[] = "heap-backed-text";
  ASSERT_EQ(talos_rt_v1_string_create(lane, heapText, sizeof(heapText) - 1,
                                      &heapString),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 heapStringRoot{};
  ASSERT_EQ(
      talos_rt_v1_gc_managed_root_push(lane, &heapStringRoot, &heapString),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &heapString, nullptr, 64),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(vpi_get(vpiSize, stringVariable), sizeof(heapText) - 1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  expectString(heapText, sizeof(heapText) - 1);
  vpiHandle scratchHandle = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(scratchHandle, nullptr);
  s_vpi_value scratchRead{};
  scratchRead.format = vpiObjTypeVal;
  vpi_get_value(scratchHandle, &scratchRead);
  ASSERT_EQ(scratchRead.format, vpiStringVal);
  ASSERT_NE(scratchRead.value.str, nullptr);
  const char *detachedScratch = scratchRead.value.str;
  EXPECT_EQ(vpi_release_handle(scratchHandle), 1);

  // Replacing the state word before removing its last root makes reclamation
  // deterministic and exercises the lifetime boundary guarded by the query.
  talos_rt_string_v1 emptyString = 0;
  ASSERT_EQ(
      talos_rt_v1_design_write(context, cursor, &emptyString, nullptr, 64),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &heapStringRoot),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_STREQ(detachedScratch, heapText);
  EXPECT_EQ(talos_rt_validate_string(context, heapString),
            TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(vpi_get(vpiSize, stringVariable), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &heapString, nullptr, 64),
            TALOS_RT_OK);
  EXPECT_EQ(vpi_get(vpiSize, stringVariable), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  s_vpi_value invalidRead{};
  invalidRead.format = vpiStringVal;
  vpi_get_value(stringVariable, &invalidRead);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  ASSERT_EQ(
      talos_rt_v1_design_write(context, cursor, &emptyString, nullptr, 64),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);

  talos_rt_context *foreignContext = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create(&foreignContext), TALOS_RT_OK);
  talos_rt_gc_lane_v1 *foreignLane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(foreignContext, &foreignLane),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(foreignLane), TALOS_RT_OK);
  talos_rt_string_v1 foreignString = 0;
  constexpr char foreignText[] = "foreign-heap-string";
  ASSERT_EQ(talos_rt_v1_string_create(foreignLane, foreignText,
                                      sizeof(foreignText) - 1, &foreignString),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 foreignStringRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(foreignLane, &foreignStringRoot,
                                             &foreignString),
            TALOS_RT_OK);
  talos_rt_object_v1 *foreignStringObject =
      talos_rt_object_from_managed_word(foreignString);
  ASSERT_NE(foreignStringObject, nullptr);
  ASSERT_EQ(talos_rt_v1_gc_pin(foreignContext, foreignStringObject),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_managed_root_pop(foreignLane, &foreignStringRoot),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(foreignLane), TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_design_write(context, cursor, &foreignString, nullptr, 64),
      TALOS_RT_OK);
  EXPECT_EQ(vpi_get(vpiSize, stringVariable), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  invalidRead = {};
  invalidRead.format = vpiStringVal;
  vpi_get_value(stringVariable, &invalidRead);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  ASSERT_EQ(
      talos_rt_v1_design_write(context, cursor, &emptyString, nullptr, 64),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_unpin(foreignContext, foreignStringObject),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(foreignLane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(foreignContext);

  EXPECT_EQ(vpi_release_handle(stringVariable), 1);
  talos_rt_v1_context_destroy(context);

  Fixture protectedFixture;
  protectedFixture.database = makeManagedScalarDatabase(vpiStringVar, true);
  protectedFixture.execution.design_database = protectedFixture.database.data();
  protectedFixture.execution.design_database_size =
      protectedFixture.database.size();
  context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&protectedFixture.execution,
                                                  &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  stringVariable = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(stringVariable, nullptr);
  EXPECT_EQ(vpi_get(vpiIsProtected, stringVariable), 1);
  EXPECT_EQ(vpi_get(vpiSize, stringVariable), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  s_vpi_value protectedRead{};
  protectedRead.format = vpiStringVal;
  protectedRead.value.str = reinterpret_cast<PLI_BYTE8 *>(uintptr_t{1});
  vpi_get_value(stringVariable, &protectedRead);
  EXPECT_EQ(protectedRead.value.str,
            reinterpret_cast<PLI_BYTE8 *>(uintptr_t{1}));
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  vpiHandle staleHandle = stringVariable;
  talos_rt_v1_context_destroy(context);
  protectedRead = {};
  protectedRead.format = vpiStringVal;
  protectedRead.value.str = reinterpret_cast<PLI_BYTE8 *>(uintptr_t{1});
  vpi_get_value(staleHandle, &protectedRead);
  EXPECT_EQ(protectedRead.value.str,
            reinterpret_cast<PLI_BYTE8 *>(uintptr_t{1}));
}

TEST(VPI, IndexedStringVariableSizeReadsTheSelectedManagedWord) {
  Fixture fixture;
  fixture.database = makeVPIManagedStringArrayDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle array = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(array, nullptr);
  vpiHandle element = vpi_handle_by_index(array, 0);
  ASSERT_NE(element, nullptr);
  EXPECT_EQ(vpi_get(vpiType, element), vpiStringVar);

  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                      reinterpret_cast<const uint8_t *>(name),
                                      std::strlen(name), &cursor),
            TALOS_RT_OK);
  talos_rt_string_v1 selectedString = 0;
  ASSERT_EQ(talos_rt_v1_string_create(nullptr, "indexed", 7, &selectedString),
            TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_design_write(context, cursor, &selectedString, nullptr, 64),
      TALOS_RT_OK);
  EXPECT_EQ(vpi_get(vpiSize, element), 7);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  s_vpi_value read{};
  read.format = vpiStringVal;
  vpi_get_value(element, &read);
  ASSERT_NE(read.value.str, nullptr);
  EXPECT_STREQ(read.value.str, "indexed");
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(element), 1);
  EXPECT_EQ(vpi_release_handle(array), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, StringValueSurvivesConcurrentReplacementAndCollection) {
  Fixture fixture;
  fixture.database = makeManagedScalarDatabase(vpiStringVar);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle handle = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(handle, nullptr);
  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                      reinterpret_cast<const uint8_t *>(name),
                                      std::strlen(name), &cursor),
            TALOS_RT_OK);

  constexpr char first[] = "AAAAAAAA-heap-backed-string";
  constexpr char second[] = "BBBBBBBB-heap-backed-string";
  std::atomic<bool> done{false};
  std::atomic<unsigned> failureStep{0};
  std::thread writer([&] {
    talos_rt_gc_lane_v1 *lane = nullptr;
    bool laneEntered = false;
    if (talos_rt_v1_gc_lane_create(context, &lane) != TALOS_RT_OK) {
      failureStep = 1;
      done = true;
      return;
    }
    if (talos_rt_v1_gc_lane_enter(lane) != TALOS_RT_OK) {
      failureStep = 2;
    } else {
      laneEntered = true;
    }
    talos_rt_string_v1 current = 0;
    talos_rt_gc_managed_root_v1 currentRoot{};
    bool currentRootPushed = false;
    if (failureStep == 0 && talos_rt_v1_gc_managed_root_push(
                                lane, &currentRoot, &current) != TALOS_RT_OK)
      failureStep = 3;
    else if (failureStep == 0)
      currentRootPushed = true;
    for (unsigned iteration = 0; iteration != 200 && failureStep == 0;
         ++iteration) {
      const char *text = iteration & 1 ? first : second;
      const uint64_t size =
          iteration & 1 ? sizeof(first) - 1 : sizeof(second) - 1;
      talos_rt_string_v1 string = 0;
      if (talos_rt_v1_string_create(lane, text, size, &string) != TALOS_RT_OK) {
        failureStep = 4;
        break;
      }
      if (talos_rt_v1_design_write(context, cursor, &string, nullptr, 64) !=
          TALOS_RT_OK)
        failureStep = 5;
      if (failureStep == 0)
        current = string;
      if (failureStep == 0 && talos_rt_v1_gc_collect(lane) != TALOS_RT_OK)
        failureStep = 6;
    }
    talos_rt_string_v1 empty = 0;
    if (failureStep == 0 &&
        talos_rt_v1_design_write(context, cursor, &empty, nullptr, 64) !=
            TALOS_RT_OK)
      failureStep = 7;
    current = empty;
    if (currentRootPushed &&
        talos_rt_v1_gc_managed_root_pop(lane, &currentRoot) != TALOS_RT_OK)
      failureStep = 8;
    if (laneEntered && talos_rt_v1_gc_lane_leave(lane) != TALOS_RT_OK)
      failureStep = 9;
    if (talos_rt_v1_gc_lane_destroy(lane) != TALOS_RT_OK)
      failureStep = 10;
    done = true;
  });

  while (!done) {
    s_vpi_value read{};
    read.format = vpiStringVal;
    vpi_get_value(handle, &read);
    if (vpi_chk_error(nullptr) != 0 || !read.value.str) {
      failureStep = 11;
      break;
    }
    if (read.value.str[0] != '\0' && std::strcmp(read.value.str, first) != 0 &&
        std::strcmp(read.value.str, second) != 0) {
      failureStep = 12;
      break;
    }
  }
  writer.join();
  EXPECT_EQ(failureStep, 0u);
  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ClassVariableObjectIdTracksLiveManagedIdentity) {
  Fixture fixture;
  fixture.database = makeManagedScalarDatabase(vpiClassVar);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  const auto *idProperty =
      talos::reflection::findVPIProperty(vpiClassVar, vpiObjId);
  ASSERT_NE(idProperty, nullptr);
  EXPECT_EQ(idProperty->valueKind,
            talos::reflection::VPIPropertyValueKind::Int64);
  EXPECT_EQ(idProperty->realization,
            talos::reflection::VPIPropertyRealization::Runtime);

  char name[] = "top.value";
  vpiHandle firstHandle = vpi_handle_by_name(name, nullptr);
  vpiHandle aliasHandle = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(firstHandle, nullptr);
  ASSERT_NE(aliasHandle, nullptr);
  EXPECT_EQ(vpi_compare_objects(firstHandle, aliasHandle), 1);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), 0);
  EXPECT_EQ(vpi_handle(vpiClassObj, firstHandle), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_get(vpiObjId, firstHandle), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  const char className[] = "vpi_test_class";
  const talos_rt_class_descriptor_v1 classDescriptor{TALOS_RT_VERSION,
                                                     0,
                                                     UINT64_C(0x565049),
                                                     sizeof(void *),
                                                     alignof(void *),
                                                     nullptr,
                                                     nullptr,
                                                     0,
                                                     nullptr,
                                                     nullptr,
                                                     0,
                                                     className,
                                                     sizeof(className) - 1,
                                                     nullptr,
                                                     nullptr,
                                                     0,
                                                     0,
                                                     0,
                                                     0,
                                                     nullptr,
                                                     0,
                                                     nullptr};
  talos_rt_object_v1 *firstObject = nullptr;
  talos_rt_object_v1 *secondObject = nullptr;
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &classDescriptor, &firstObject),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 firstRoot{};
  talos_rt_gc_root_v1 secondRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &firstRoot, &firstObject),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &classDescriptor, &secondObject),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &secondRoot, &secondObject),
            TALOS_RT_OK);

  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                      reinterpret_cast<const uint8_t *>(name),
                                      std::strlen(name), &cursor),
            TALOS_RT_OK);
  uint64_t firstWord = talos_rt_managed_word_from_object(firstObject);
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &firstWord, nullptr, 64),
            TALOS_RT_OK);
  const PLI_INT64 firstIdentity =
      static_cast<PLI_INT64>(talos_rt_v1_object_id(firstObject));
  ASSERT_NE(firstIdentity, 0);
  vpiHandle firstObjectHandle = vpi_handle(vpiClassObj, firstHandle);
  vpiHandle aliasObjectHandle = vpi_handle(vpiClassObj, aliasHandle);
  ASSERT_NE(firstObjectHandle, nullptr);
  ASSERT_NE(aliasObjectHandle, nullptr);
  EXPECT_EQ(vpi_get(vpiType, firstObjectHandle), vpiClassObj);
  EXPECT_EQ(vpi_get(vpiIsProtected, firstObjectHandle), 0);
  EXPECT_EQ(vpi_get(vpiAllocScheme, firstObjectHandle), vpiDynamicScheme);
  EXPECT_EQ(vpi_get64(vpiObjId, firstObjectHandle), firstIdentity);
  EXPECT_EQ(vpi_compare_objects(firstObjectHandle, aliasObjectHandle), 1);
  EXPECT_EQ(vpi_compare_objects(firstObjectHandle, firstHandle), 0);

  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), firstIdentity);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), firstIdentity);
  EXPECT_EQ(vpi_get64(vpiObjId, aliasHandle), firstIdentity);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), firstIdentity);

  uint64_t secondWord = talos_rt_managed_word_from_object(secondObject);
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &secondWord, nullptr, 64),
            TALOS_RT_OK);
  const PLI_INT64 secondIdentity =
      static_cast<PLI_INT64>(talos_rt_v1_object_id(secondObject));
  ASSERT_NE(secondIdentity, 0);
  vpiHandle secondObjectHandle = vpi_handle(vpiClassObj, firstHandle);
  ASSERT_NE(secondObjectHandle, nullptr);
  EXPECT_EQ(vpi_get64(vpiObjId, firstObjectHandle), firstIdentity);
  EXPECT_EQ(vpi_get64(vpiObjId, secondObjectHandle), secondIdentity);
  EXPECT_EQ(vpi_compare_objects(firstObjectHandle, secondObjectHandle), 0);
  EXPECT_EQ(vpi_release_handle(secondObjectHandle), 1);

  EXPECT_NE(secondIdentity, firstIdentity);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), secondIdentity);
  EXPECT_EQ(vpi_get64(vpiObjId, aliasHandle), secondIdentity);

  talos_rt_string_v1 wrongKind = 0;
  constexpr char wrongKindText[] = "not-a-class-object";
  ASSERT_EQ(talos_rt_v1_string_create(lane, wrongKindText,
                                      sizeof(wrongKindText) - 1, &wrongKind),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 wrongKindRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &wrongKindRoot, &wrongKind),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &wrongKind, nullptr, 64),
            TALOS_RT_OK);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  ASSERT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &wrongKindRoot), TALOS_RT_OK);

  EXPECT_EQ(vpi_release_handle(aliasHandle), 1);
  EXPECT_EQ(vpi_get64(vpiObjId, aliasHandle), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  uint64_t nullWord = 0;
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &nullWord, nullptr, 64),
            TALOS_RT_OK);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), 0);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &secondRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &firstRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  // VPI references are weak: after SV roots disappear, collection releases
  // every handle to the object (37.2.2), including aliases.
  EXPECT_EQ(vpi_get(vpiType, firstObjectHandle), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get64(vpiObjId, aliasObjectHandle), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(firstObjectHandle), 0);
  EXPECT_EQ(vpi_release_handle(aliasObjectHandle), 0);
  EXPECT_EQ(talos_rt_v1_object_id(firstObject), 0u);
  EXPECT_EQ(talos_rt_v1_object_id(secondObject), 0u);
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &firstWord, nullptr, 64),
            TALOS_RT_OK);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &nullWord, nullptr, 64),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);

  talos_rt_context *foreignContext = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create(&foreignContext), TALOS_RT_OK);
  talos_rt_gc_lane_v1 *foreignLane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(foreignContext, &foreignLane),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(foreignLane), TALOS_RT_OK);
  talos_rt_object_v1 *foreignObject = nullptr;
  ASSERT_EQ(talos_rt_v1_object_allocate(foreignLane, &classDescriptor,
                                        &foreignObject),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 foreignRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(foreignLane, &foreignRoot, &foreignObject),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_pin(foreignContext, foreignObject), TALOS_RT_OK);
  const uint64_t foreignWord = talos_rt_managed_word_from_object(foreignObject);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(foreignLane, &foreignRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(foreignLane), TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_design_write(context, cursor, &foreignWord, nullptr, 64),
      TALOS_RT_OK);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &nullWord, nullptr, 64),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_unpin(foreignContext, foreignObject), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(foreignLane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(foreignContext);

  EXPECT_EQ(vpi_release_handle(firstHandle), 1);
  talos_rt_v1_context_destroy(context);

  Fixture protectedFixture;
  protectedFixture.database = makeManagedScalarDatabase(vpiClassVar, true);
  protectedFixture.execution.design_database = protectedFixture.database.data();
  protectedFixture.execution.design_database_size =
      protectedFixture.database.size();
  context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&protectedFixture.execution,
                                                  &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  firstHandle = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(firstHandle, nullptr);
  EXPECT_EQ(vpi_get64(vpiObjId, firstHandle), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(firstHandle), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ProcessClassObjectsRetainIdentityAndTypespecAfterExit) {
  Fixture fixture;
  fixture.database =
      makeBuiltinClassVariableDatabase(TALOS_RT_DESIGN_SEMANTIC_PROCESS);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle variable = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(variable, nullptr);
  EXPECT_EQ(vpi_get64(vpiObjId, variable), 0);
  EXPECT_EQ(vpi_handle(vpiClassObj, variable), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  vpiHandle declaredType = vpi_handle(vpiClassTypespec, variable);
  ASSERT_NE(declaredType, nullptr);
  EXPECT_EQ(vpi_get(vpiClassType, declaredType), vpiProcessClass);
  EXPECT_STREQ(vpi_get_str(vpiName, declaredType), "process");
  EXPECT_EQ(vpi_handle(vpiClassDefn, declaredType), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                      reinterpret_cast<const uint8_t *>(name),
                                      std::strlen(name), &cursor),
            TALOS_RT_OK);
  std::array<uint64_t, 2> tokens{};
  std::array<PLI_INT64, 2> identities{};
  std::array<vpiHandle, 2> objects{};
  for (size_t i = 0; i != tokens.size(); ++i) {
    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(talos_rt_v1_process_instance_create_for_context(
                  context, &fixture.descriptor, &instance),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
    tokens[i] = talos_rt_v1_scheduler_process_token(context, instance);
    ASSERT_NE(tokens[i], 0u);
    ASSERT_EQ(
        talos_rt_v1_design_write(context, cursor, &tokens[i], nullptr, 64),
        TALOS_RT_OK);
    objects[i] = vpi_handle(vpiClassObj, variable);
    ASSERT_NE(objects[i], nullptr);
    identities[i] = vpi_get64(vpiObjId, objects[i]);
    ASSERT_GT(identities[i], 0);
    EXPECT_EQ(vpi_get64(vpiObjId, variable), identities[i]);
    EXPECT_EQ(vpi_get(vpiType, objects[i]), vpiClassObj);
    EXPECT_EQ(vpi_get(vpiAllocScheme, objects[i]), vpiDynamicScheme);
    EXPECT_EQ(vpi_get(vpiIsProtected, objects[i]), 0);
    vpiHandle alias = vpi_handle(vpiClassObj, variable);
    ASSERT_NE(alias, nullptr);
    EXPECT_EQ(vpi_compare_objects(objects[i], alias), 1);
    EXPECT_EQ(vpi_compare_objects(objects[i], variable), 0);
    EXPECT_EQ(vpi_release_handle(alias), 1);
    vpiHandle actualType = vpi_handle(vpiClassTypespec, objects[i]);
    ASSERT_NE(actualType, nullptr);
    EXPECT_EQ(vpi_compare_objects(declaredType, actualType), 1);
    EXPECT_EQ(vpi_get(vpiClassType, actualType), vpiProcessClass);
    EXPECT_EQ(vpi_handle(vpiClassDefn, actualType), nullptr);
    EXPECT_EQ(vpi_release_handle(actualType), 1);
    for (PLI_INT32 selector :
         {vpiVariables, vpiMethods, vpiWaitingProcesses, vpiMessages}) {
      EXPECT_EQ(vpi_iterate(selector, objects[i]), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
    }
  }
  EXPECT_NE(identities[0], identities[1]);
  EXPECT_EQ(vpi_compare_objects(objects[0], objects[1]), 0);
  talos_rt_process_control_disposition disposition{};
  ASSERT_EQ(talos_rt_v1_process_control(context, tokens[1],
                                        TALOS_RT_PROCESS_CONTROL_KILL,
                                        &disposition),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  for (size_t i = 0; i != tokens.size(); ++i) {
    talos_rt_process_state state{};
    ASSERT_EQ(talos_rt_v1_process_status(context, tokens[i], &state),
              TALOS_RT_OK);
    EXPECT_EQ(state,
              i == 0 ? TALOS_RT_PROCESS_FINISHED : TALOS_RT_PROCESS_KILLED);
    EXPECT_EQ(vpi_get64(vpiObjId, objects[i]), identities[i]);
    ASSERT_EQ(
        talos_rt_v1_design_write(context, cursor, &tokens[i], nullptr, 64),
        TALOS_RT_OK);
    EXPECT_EQ(vpi_get64(vpiObjId, variable), identities[i]);
    vpiHandle alias = vpi_handle(vpiClassObj, variable);
    ASSERT_NE(alias, nullptr);
    EXPECT_EQ(vpi_compare_objects(alias, objects[i]), 1);
    EXPECT_EQ(vpi_release_handle(alias), 1);
  }
  // The native/design tag is part of a process reference, not an address bit.
  uint64_t unknown = tokens[0] & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &unknown, nullptr, 64),
            TALOS_RT_OK);
  EXPECT_EQ(vpi_get64(vpiObjId, variable), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  EXPECT_EQ(vpi_handle(vpiClassObj, variable), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  uint64_t nullWord = 0;
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &nullWord, nullptr, 64),
            TALOS_RT_OK);
  EXPECT_EQ(vpi_handle(vpiClassObj, variable), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (vpiHandle object : objects)
    EXPECT_EQ(vpi_release_handle(object), 1);
  EXPECT_EQ(vpi_release_handle(declaredType), 1);
  EXPECT_EQ(vpi_release_handle(variable), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ProcessMailboxMessagesRetainIdentityAfterExitAndMailboxCollection) {
  Fixture fixture;
  fixture.database =
      makeBuiltinClassVariableDatabase(TALOS_RT_DESIGN_SEMANTIC_MAILBOX);
  using namespace talos::reflection;
  const HeaderView header(fixture.database.data());
  const SemanticDirectoryView directory(fixture.database.data() +
                                        header.getReserved());
  ASSERT_EQ(directory.getSemanticTypeCount(), 2u);
  // The mailbox's element is a process value, represented by a logical
  // scheduler token, not a managed-heap pointer or an integral VPI expression.
  SemanticTypeWriter element(fixture.database.data() +
                             directory.getSemanticTypeOffset() +
                             SemanticTypeLayout.size);
  element.setKindAndFlags(
      TALOS_RT_DESIGN_SEMANTIC_PROCESS |
      (vpiClassTypespec << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  element.setLeft(0);
  element.setRight(0);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  talos_rt_object_v1 *mailbox = nullptr;
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &mailbox), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_mailbox_create_typed(lane, 301, TALOS_RT_ELEMENT_BITS,
                                             0, 8, 8, 64, nullptr, 0, 0,
                                             &mailbox),
            TALOS_RT_OK);
  char name[] = "top.value";
  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                      reinterpret_cast<const uint8_t *>(name),
                                      std::strlen(name), &cursor),
            TALOS_RT_OK);
  const uint64_t mailboxWord = talos_rt_managed_word_from_object(mailbox);
  ASSERT_EQ(
      talos_rt_v1_design_write(context, cursor, &mailboxWord, nullptr, 64),
      TALOS_RT_OK);
  vpiHandle variable = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(variable, nullptr);
  vpiHandle object = vpi_handle(vpiClassObj, variable);
  ASSERT_NE(object, nullptr);
  std::array<uint64_t, 2> tokens{}, identities{};
  for (size_t i = 0; i != tokens.size(); ++i) {
    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(talos_rt_v1_process_instance_create_for_context(
                  context, &fixture.descriptor, &instance),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
    tokens[i] = talos_rt_v1_scheduler_process_token(context, instance);
    ASSERT_NE(tokens[i], 0u);
    ASSERT_EQ(
        talos_rt_process_object_identity(context, tokens[i], &identities[i]),
        TALOS_RT_OK);
  }
  const std::array<uint64_t, 4> words{tokens[0], tokens[1], tokens[0], 0};
  for (uint64_t word : words) {
    uint32_t success = 0;
    ASSERT_EQ(
        talos_rt_v1_mailbox_try_put(lane, mailbox, &word, nullptr, &success),
        TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
  }
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  vpiHandle iterator = vpi_iterate(vpiMessages, object);
  ASSERT_NE(iterator, nullptr);
  EXPECT_EQ(vpi_get(vpiIteratorType, iterator), vpiMessages);
  vpiHandle use = vpi_handle(vpiUse, iterator);
  ASSERT_NE(use, nullptr);
  EXPECT_EQ(vpi_compare_objects(use, object), 1);
  EXPECT_EQ(vpi_release_handle(use), 1);
  std::array<vpiHandle, 4> messages{}, types{};
  std::array<vpiHandle, 3> processObjects{};
  for (size_t i = 0; i != messages.size(); ++i) {
    messages[i] = vpi_scan(iterator);
    ASSERT_NE(messages[i], nullptr);
    EXPECT_EQ(vpi_get(vpiType, messages[i]), vpiClassVar);
    EXPECT_EQ(vpi_get64(vpiObjId, messages[i]),
              i == 3 ? 0 : static_cast<PLI_INT64>(identities[i == 1 ? 1 : 0]));
    types[i] = vpi_handle(vpiClassTypespec, messages[i]);
    ASSERT_NE(types[i], nullptr);
    EXPECT_EQ(vpi_get(vpiClassType, types[i]), vpiProcessClass);
    EXPECT_STREQ(vpi_get_str(vpiName, types[i]), "process");
    EXPECT_EQ(vpi_handle(vpiClassDefn, types[i]), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    if (i == 3) {
      EXPECT_EQ(vpi_handle(vpiClassObj, messages[i]), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
    } else {
      processObjects[i] = vpi_handle(vpiClassObj, messages[i]);
      ASSERT_NE(processObjects[i], nullptr);
      vpiHandle actual = vpi_handle(vpiClassTypespec, processObjects[i]);
      ASSERT_NE(actual, nullptr);
      EXPECT_EQ(vpi_compare_objects(actual, types[i]), 1);
      EXPECT_EQ(vpi_release_handle(actual), 1);
    }
  }
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  EXPECT_EQ(vpi_compare_objects(messages[0], messages[2]), 0);
  EXPECT_EQ(vpi_compare_objects(processObjects[0], processObjects[2]), 1);
  EXPECT_EQ(vpi_compare_objects(processObjects[0], processObjects[1]), 0);
  vpiHandle pending = vpi_iterate(vpiMessages, object);
  ASSERT_NE(pending, nullptr);

  talos_rt_process_control_disposition disposition{};
  ASSERT_EQ(talos_rt_v1_process_control(context, tokens[1],
                                        TALOS_RT_PROCESS_CONTROL_KILL,
                                        &disposition),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  for (size_t i = 0; i != tokens.size(); ++i) {
    talos_rt_process_state state{};
    ASSERT_EQ(talos_rt_v1_process_status(context, tokens[i], &state),
              TALOS_RT_OK);
    EXPECT_EQ(state, i ? TALOS_RT_PROCESS_KILLED : TALOS_RT_PROCESS_FINISHED);
    EXPECT_EQ(vpi_get64(vpiObjId, processObjects[i]),
              static_cast<PLI_INT64>(identities[i]));
  }
  const uint64_t zero = 0;
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &zero, nullptr, 64),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  talos_rt_gc_statistics_v1 statistics{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &statistics), TALOS_RT_OK);
  EXPECT_EQ(statistics.live_objects, 0u);
  EXPECT_EQ(vpi_get(vpiType, object), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_scan(pending), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  // Process class objects are context identities and outlive execution.
  // Their snapshot expressions remain valid after the mailbox is reclaimed.
  for (size_t i = 0; i != messages.size(); ++i) {
    EXPECT_EQ(vpi_get(vpiType, messages[i]), vpiClassVar);
    EXPECT_EQ(vpi_get64(vpiObjId, messages[i]),
              i == 3 ? 0 : static_cast<PLI_INT64>(identities[i == 1 ? 1 : 0]));
    EXPECT_EQ(vpi_get(vpiClassType, types[i]), vpiProcessClass);
    if (i != 3) {
      vpiHandle alias = vpi_handle(vpiClassObj, messages[i]);
      ASSERT_NE(alias, nullptr);
      EXPECT_EQ(vpi_compare_objects(alias, processObjects[i]), 1);
      EXPECT_EQ(vpi_release_handle(alias), 1);
      EXPECT_EQ(vpi_release_handle(processObjects[i]), 1);
    }
    EXPECT_EQ(vpi_release_handle(types[i]), 1);
    EXPECT_EQ(vpi_release_handle(messages[i]), 1);
  }
  EXPECT_EQ(vpi_release_handle(variable), 1);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, BuiltinClassObjectsHaveWeakIdentityAndExactDeclaredKinds) {
  for (uint32_t kind :
       {TALOS_RT_DESIGN_SEMANTIC_MAILBOX, TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE}) {
    SCOPED_TRACE(kind);
    Fixture fixture;
    fixture.database = makeBuiltinClassVariableDatabase(kind);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    talos_rt_gc_lane_v1 *lane = nullptr;
    ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle variable = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(variable, nullptr);
    EXPECT_EQ(vpi_get64(vpiObjId, variable), 0);
    EXPECT_EQ(vpi_handle(vpiClassObj, variable), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    vpiHandle declared = vpi_handle(vpiClassTypespec, variable);
    ASSERT_NE(declared, nullptr);
    EXPECT_EQ(vpi_get(vpiClassType, declared),
              kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX ? vpiMailboxClass
                                                       : vpiSemaphoreClass);
    EXPECT_NE(vpi_get_str(vpiName, declared), nullptr);
    EXPECT_EQ(vpi_handle(vpiClassDefn, declared), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);

    std::array<talos_rt_object_v1 *, 3> objects{};
    talos_rt_gc_root_range_v1 roots{};
    ASSERT_EQ(talos_rt_v1_gc_root_range_push(lane, &roots, objects.data(),
                                             objects.size()),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_mailbox_create_typed(lane, 99, TALOS_RT_ELEMENT_BITS,
                                               0, 4, 4, 32, nullptr, 0, 0,
                                               &objects[0]),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_semaphore_create(lane, 1, &objects[1]), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_container_create_typed(
                  lane, TALOS_RT_CONTAINER_QUEUE, 99, TALOS_RT_ELEMENT_BITS, 0,
                  4, 4, 32, nullptr, 0, 0, UINT64_MAX, &objects[2]),
              TALOS_RT_OK);
    talos_rt_design_cursor_v1 cursor{};
    ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                        reinterpret_cast<const uint8_t *>(name),
                                        std::strlen(name), &cursor),
              TALOS_RT_OK);
    const size_t selected = kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX ? 0 : 1;
    const uint64_t word = talos_rt_managed_word_from_object(objects[selected]);
    ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &word, nullptr, 64),
              TALOS_RT_OK);
    vpiHandle object = vpi_handle(vpiClassObj, variable);
    vpiHandle alias = vpi_handle(vpiClassObj, variable);
    ASSERT_NE(object, nullptr);
    ASSERT_NE(alias, nullptr);
    const auto identity =
        static_cast<PLI_INT64>(talos_rt_v1_object_id(objects[selected]));
    EXPECT_EQ(vpi_get64(vpiObjId, object), identity);
    EXPECT_EQ(vpi_get64(vpiObjId, variable), identity);
    EXPECT_EQ(vpi_compare_objects(object, alias), 1);
    EXPECT_EQ(vpi_get(vpiAllocScheme, object), vpiDynamicScheme);
    vpiHandle actual = vpi_handle(vpiClassTypespec, object);
    ASSERT_NE(actual, nullptr);
    EXPECT_EQ(vpi_compare_objects(declared, actual), 1);
    EXPECT_EQ(vpi_handle(vpiClassDefn, actual), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    for (PLI_INT32 selector :
         {vpiVariables, vpiMethods, vpiNamedEvent, vpiConstraint}) {
      EXPECT_EQ(vpi_iterate(selector, object), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
    }
    for (size_t wrong : {1 - selected, size_t{2}}) {
      const uint64_t invalid =
          talos_rt_managed_word_from_object(objects[wrong]);
      ASSERT_EQ(
          talos_rt_v1_design_write(context, cursor, &invalid, nullptr, 64),
          TALOS_RT_OK);
      EXPECT_EQ(vpi_get64(vpiObjId, variable), vpiUndefined);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
      EXPECT_EQ(vpi_handle(vpiClassObj, variable), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
    }
    const uint64_t nullWord = 0;
    ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &nullWord, nullptr, 64),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_range_pop(lane, &roots), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
    EXPECT_EQ(vpi_get(vpiType, object), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
    EXPECT_EQ(vpi_release_handle(alias), 0);
    EXPECT_EQ(vpi_get(vpiType, actual), vpiClassTypespec);
    EXPECT_EQ(vpi_release_handle(actual), 1);
    EXPECT_EQ(vpi_release_handle(declared), 1);
    EXPECT_EQ(vpi_release_handle(variable), 1);
    ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, ManagedQueriesRejectFourStateAndUnknownPhysicalStorage) {
  for (PLI_INT32 exactType : {vpiStringVar, vpiClassVar}) {
    Fixture fixture;
    fixture.database = makeManagedScalarDatabase(exactType, false, true);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

    char name[] = "top.value";
    vpiHandle handle = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(handle, nullptr);
    talos_rt_design_cursor_v1 cursor{};
    ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                        reinterpret_cast<const uint8_t *>(name),
                                        std::strlen(name), &cursor),
              TALOS_RT_OK);
    uint64_t value = 0;
    uint64_t unknown = 1;
    ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &value, &unknown, 64),
              TALOS_RT_OK);
    if (exactType == vpiStringVar)
      EXPECT_EQ(vpi_get(vpiSize, handle), vpiUndefined);
    else
      EXPECT_EQ(vpi_get64(vpiObjId, handle), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
    if (exactType == vpiStringVar) {
      s_vpi_value read{};
      read.format = vpiStringVal;
      vpi_get_value(handle, &read);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
    }

    unknown = 0;
    ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &value, &unknown, 64),
              TALOS_RT_OK);
    if (exactType == vpiStringVar)
      EXPECT_EQ(vpi_get(vpiSize, handle), vpiUndefined);
    else
      EXPECT_EQ(vpi_get64(vpiObjId, handle), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
    if (exactType == vpiStringVar) {
      s_vpi_value read{};
      read.format = vpiStringVal;
      vpi_get_value(handle, &read);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
    }
    EXPECT_EQ(vpi_release_handle(handle), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, StringValueRejectsWrongWidthPhysicalStorage) {
  Fixture fixture;
  fixture.database = makeManagedScalarDatabase(vpiStringVar);
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t typeOffset = 336;
  put64(fixture.database, objectOffset + 56, 32);
  put64(fixture.database, objectOffset + 64, 31);
  put64(fixture.database, typeOffset + 8, 32);
  put64(fixture.database, typeOffset + 16, 31);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle handle = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(handle, nullptr);
  s_vpi_value read{};
  read.format = vpiStringVal;
  vpi_get_value(handle, &read);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiInternal);
  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, FixedPropertiesEnforceProtectedObjectAccess) {
  Fixture fixture;
  fixture.database = makeFixedPropertyDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char rootName[] = "$root";
  char valueName[] = "top.value";
  vpiHandle root = vpi_handle_by_name(rootName, nullptr);
  vpiHandle value = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(value, nullptr); // Direct lookup may return a protected target.
  EXPECT_EQ(vpi_get(vpiType, value), vpiReg);
  EXPECT_STREQ(vpi_get_str(vpiType, value), "vpiReg");
  EXPECT_EQ(vpi_get(vpiIsProtected, value), 1);
  EXPECT_EQ(vpi_get(vpiSize, value), 65); // LRM protected-expression exception.
  EXPECT_EQ(vpi_get(vpiAllocScheme, value), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get(vpiValid, value), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get_str(vpiName, value), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get64(vpiObjId, value), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_handle(vpiScope, value), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_iterate(vpiReg, value), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_handle_by_index(value, 0), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  PLI_INT32 indices[] = {0, 0};
  EXPECT_EQ(vpi_handle_by_multi_index(value, 2, indices), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  s_vpi_value read{};
  read.format = vpiIntVal;
  read.value.integer = 123;
  vpi_get_value(value, &read);
  EXPECT_EQ(read.value.integer, 123);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  s_vpi_arrayvalue arrayRead{};
  vpi_get_value_array(value, &arrayRead, 0, 1);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  s_vpi_delay delays{};
  vpi_get_delays(value, &delays);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  s_vpi_time objectTime{};
  objectTime.type = vpiSimTime;
  objectTime.low = 123;
  vpi_get_time(value, &objectTime);
  EXPECT_EQ(objectTime.low, 123u);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_handle_multi(vpiInterModPath, value, root), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  char relative[] = "child";
  EXPECT_EQ(vpi_handle_by_name(relative, value), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  char absolute[] = "$root";
  EXPECT_EQ(vpi_handle_by_name(absolute, value), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  vpiHandle iterator = vpi_iterate(vpiReg, root);
  ASSERT_NE(iterator, nullptr);
  vpiHandle traversed = vpi_scan(iterator);
  ASSERT_NE(traversed, nullptr); // Unprotected traversal may yield it.
  EXPECT_EQ(vpi_get(vpiIsProtected, traversed), 1);
  EXPECT_EQ(vpi_handle(vpiScope, traversed), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  EXPECT_EQ(vpi_release_handle(traversed), 1);
  EXPECT_EQ(vpi_release_handle(value), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, RejectsMalformedFixedPropertySections) {
  auto rejected = [](auto mutate) {
    Fixture fixture;
    fixture.database = makeFixedPropertyDatabase();
    // HeaderReserved is the low 32-bit word at offset 12.
    const uint32_t directoryOffset =
        static_cast<uint32_t>(fixture.database[12]) |
        (static_cast<uint32_t>(fixture.database[13]) << 8) |
        (static_cast<uint32_t>(fixture.database[14]) << 16) |
        (static_cast<uint32_t>(fixture.database[15]) << 24);
    const uint64_t properties = get64(fixture.database, directoryOffset + 112);
    mutate(fixture.database, directoryOffset, properties);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  };
  rejected([](auto &bytes, uint32_t directory, uint64_t) {
    put64(bytes, directory + 112, bytes.size() + 1);
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put16(bytes, properties + 16 + 4, vpiDefFile); // duplicate key
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put16(bytes, properties + 6, 0); // string descriptor encoded as Boolean
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put16(bytes, properties + 2 * 16 + 4, vpiDefFile); // invalid for vpiReg
    put16(bytes, properties + 2 * 16 + 6, 3);
    put64(bytes, properties + 2 * 16 + 8, 430);
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put64(bytes, properties + 8, bytes.size()); // outside string pool
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put64(bytes, properties + 8, 431); // interior of "logic"
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put64(bytes, properties + 2 * 16 + 8, 0); // false must be absent
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put64(bytes, properties + 2 * 16 + 8, 2); // invalid Boolean payload
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put32(bytes, properties + 2 * 16, (uint32_t{1} << 30) | 1);
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put32(bytes, properties + 2 * 16, uint32_t{3} << 30); // invalid table
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put16(bytes, properties + 2 * 16 + 6, 4); // reserved flags
  });
  rejected([](auto &bytes, uint32_t, uint64_t properties) {
    put16(bytes, properties + 2 * 16 + 4, vpiSize); // Derived, not FixedImage
    put16(bytes, properties + 2 * 16 + 6, 1);
  });
}

TEST(DesignDatabase, RejectsStoredFalseScopeIdentityBooleans) {
  for (uint16_t selector : {uint16_t{vpiTop}, uint16_t{vpiUnit}}) {
    Fixture fixture;
    fixture.database = makeScopeIdentityPropertyDatabase();
    const uint32_t directoryOffset =
        static_cast<uint32_t>(fixture.database[12]) |
        (static_cast<uint32_t>(fixture.database[13]) << 8) |
        (static_cast<uint32_t>(fixture.database[14]) << 16) |
        (static_cast<uint32_t>(fixture.database[15]) << 24);
    const uint64_t properties = get64(fixture.database, directoryOffset + 112);
    // Replace the final vpiTop=true record with the requested applicable
    // Boolean selector and its forbidden explicit false payload.
    put16(fixture.database, properties + 6 * 16 + 4, selector);
    put64(fixture.database, properties + 6 * 16 + 8, 0);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN)
        << selector;
  }
}

TEST(DesignDatabase, ValidatesPackageTimePropertyPairs) {
  auto check = [](std::initializer_list<std::pair<uint16_t, int32_t>> rows,
                  talos_rt_status expected) {
    Fixture fixture;
    auto &bytes = fixture.database;
    bytes = makePackageDefinitionLocationDatabase();
    uint32_t directory = get32(bytes, 12);
    uint64_t properties = get64(bytes, directory + 112);
    bytes.resize(properties + rows.size() * 16);
    put64(bytes, 24, bytes.size());
    put64(bytes, directory + 120, rows.size());
    for (auto [selector, exponent] : rows) {
      put16(bytes, properties + 4, selector);
      put16(bytes, properties + 6, 1); // Integer property.
      put64(bytes, properties + 8, static_cast<int64_t>(exponent));
      properties += 16;
    }
    put64(bytes, 32, imageChecksum(bytes));
    fixture.execution.design_database = bytes.data();
    fixture.execution.design_database_size = bytes.size();
    fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution), expected);
  };
  check({{vpiTimeUnit, 2}, {vpiTimePrecision, -15}}, TALOS_RT_OK);
  check({{vpiTimeUnit, -9}}, TALOS_RT_INVALID_DESIGN);
  check({{vpiTimePrecision, -12}}, TALOS_RT_INVALID_DESIGN);
  check({{vpiTimeUnit, -12}, {vpiTimePrecision, -9}}, TALOS_RT_INVALID_DESIGN);
  check({{vpiTimeUnit, 3}, {vpiTimePrecision, -12}}, TALOS_RT_INVALID_DESIGN);
  check({{vpiTimeUnit, -9}, {vpiTimePrecision, -16}}, TALOS_RT_INVALID_DESIGN);
}

TEST(DesignDatabase, RejectsProtectedStatementWithoutFixedProperty) {
  Fixture fixture;
  fixture.database = makeStatementDatabase();
  put16(fixture.database, 400 + 38,
        TALOS_RT_DESIGN_STATEMENT_PROTECTED | TALOS_RT_DESIGN_STATEMENT_SCOPE);
  const uint32_t directoryOffset =
      static_cast<uint32_t>(fixture.database.size());
  const uint64_t semanticRootOffset = directoryOffset + kSemanticDirectorySize;
  const uint64_t propertyOffset = semanticRootOffset + 4;
  fixture.database.resize(propertyOffset, 0);
  put32(fixture.database, 12, directoryOffset);
  put64(fixture.database, 24, fixture.database.size());
  put64(fixture.database, directoryOffset + 32, semanticRootOffset);
  put64(fixture.database, directoryOffset + 40, 0);
  put64(fixture.database, directoryOffset + 112, propertyOffset);
  put32(fixture.database, semanticRootOffset, UINT32_MAX);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(VPI, LegacyStatementProtectionFlagIsFailClosed) {
  Fixture fixture;
  fixture.database = makeStatementDatabase();
  put16(fixture.database, 400 + 38,
        TALOS_RT_DESIGN_STATEMENT_PROTECTED | TALOS_RT_DESIGN_STATEMENT_SCOPE);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char processName[] = "top.child.proc";
  vpiHandle process = vpi_handle_by_name(processName, nullptr);
  ASSERT_NE(process, nullptr);
  vpiHandle statement = vpi_handle(vpiStmt, process);
  ASSERT_NE(statement, nullptr);
  EXPECT_EQ(vpi_get(vpiType, statement), vpiNamedBegin);
  EXPECT_EQ(vpi_get(vpiIsProtected, statement), 1);
  EXPECT_EQ(vpi_get_str(vpiName, statement), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(statement), 1);
  EXPECT_EQ(vpi_release_handle(process), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ProtectedPackageStyleNameCannotBeHierarchicalLookupIntermediate) {
  Fixture fixture;
  fixture.database = makeFixedPropertyDatabase(false);
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t stringOffset = 416;
  constexpr uint64_t indexOffset = 448;
  const uint32_t directoryOffset =
      static_cast<uint32_t>(fixture.database[12]) |
      (static_cast<uint32_t>(fixture.database[13]) << 8) |
      (static_cast<uint32_t>(fixture.database[14]) << 16) |
      (static_cast<uint32_t>(fixture.database[15]) << 24);
  const uint64_t propertyOffset =
      get64(fixture.database, directoryOffset + 112);
  fixture.database.resize(propertyOffset + 3 * 16, 0);
  put64(fixture.database, 24, fixture.database.size());
  put64(fixture.database, directoryOffset + 120, 3);
  put32(fixture.database, propertyOffset + 2 * 16, 0);
  put16(fixture.database, propertyOffset + 2 * 16 + 4, vpiIsProtected);
  put16(fixture.database, propertyOffset + 2 * 16 + 6, 0);
  put64(fixture.database, propertyOffset + 2 * 16 + 8, 1);

  // Exercise the package spelling convention directly: the intermediate
  // name retained in the immutable index includes the trailing `::`.
  std::memcpy(fixture.database.data() + stringOffset + 20, "pkg::\0", 6);
  put64(fixture.database, scopeOffset + 40, stringOffset + 20);
  struct Entry {
    uint64_t hash, name, record;
  };
  std::array<Entry, 2> entries;
  for (size_t index = 0; index != entries.size(); ++index) {
    entries[index] = {get64(fixture.database, indexOffset + index * 24),
                      get64(fixture.database, indexOffset + index * 24 + 8),
                      get64(fixture.database, indexOffset + index * 24 + 16)};
    if (entries[index].record == scopeOffset) {
      entries[index].hash = nameHash("pkg::");
      entries[index].name = stringOffset + 20;
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t index = 0; index != entries.size(); ++index) {
    put64(fixture.database, indexOffset + index * 24, entries[index].hash);
    put64(fixture.database, indexOffset + index * 24 + 8, entries[index].name);
    put64(fixture.database, indexOffset + index * 24 + 16,
          entries[index].record);
  }
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char packageName[] = "pkg::";
  char methodName[] = "pkg::C";
  vpiHandle package = vpi_handle_by_name(packageName, nullptr);
  ASSERT_NE(package, nullptr); // A protected target itself may be returned.
  EXPECT_EQ(vpi_get(vpiIsProtected, package), 1);
  EXPECT_EQ(vpi_handle_by_name(methodName, nullptr), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(package), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReleasedAndExhaustedHandlesDoNotAliasNewObjects) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  std::unordered_set<uintptr_t> tokens;
  auto remember = [&](vpiHandle handle) {
    ASSERT_NE(handle, nullptr);
    EXPECT_TRUE(tokens.insert(reinterpret_cast<uintptr_t>(handle)).second);
  };
  char rootName[] = "$root";
  for (unsigned iteration = 0; iteration != 1024; ++iteration) {
    vpiHandle root = vpi_handle_by_name(rootName, nullptr);
    remember(root);
    vpiHandle iterator = vpi_iterate(vpiReg, root);
    remember(iterator);
    vpiHandle value = vpi_scan(iterator);
    remember(value);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_release_handle(value), 1);

    s_cb_data callback{};
    callback.reason = cbEndOfSimulation;
    callback.cb_rtn = lifecycleProbeCallback;
    vpiHandle registration = vpi_register_cb(&callback);
    remember(registration);
    EXPECT_EQ(vpi_remove_cb(registration), 1);
    EXPECT_EQ(vpi_release_handle(root), 1);
  }
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ScalarAndVectorQueriesFollowNetAndVariableTypeShape) {
  struct Case {
    VPIShapeType shape;
    uint32_t exactType;
    bool scalar;
    bool vector;
  };
  constexpr std::array<Case, 13> cases{{
      {VPIShapeType::BasicScalar, vpiReg, true, false},
      {VPIShapeType::BasicVector, vpiNet, false, true},
      {VPIShapeType::BasicVector, vpiNetBit, true, false},
      {VPIShapeType::BasicVector, vpiRegBit, true, false},
      {VPIShapeType::PackedArrayOneBit, vpiPackedArrayVar, false, true},
      {VPIShapeType::UnpackedArrayOfScalar, vpiRegArray, true, false},
      {VPIShapeType::UnpackedArrayOfVector, vpiNetArray, false, true},
      {VPIShapeType::PackedStructOneBit, vpiStructVar, false, true},
      {VPIShapeType::PackedUnionOneBit, vpiUnionVar, false, true},
      {VPIShapeType::UnpackedStruct, vpiStructVar, false, false},
      {VPIShapeType::UnpackedUnion, vpiUnionVar, false, false},
      {VPIShapeType::ShortReal, vpiShortRealVar, false, false},
      {VPIShapeType::Real, vpiRealVar, false, false},
  }};

  for (const Case &testCase : cases) {
    SCOPED_TRACE(static_cast<unsigned>(testCase.shape));
    Fixture fixture;
    fixture.database = makeVPIShapeDatabase(testCase.shape, testCase.exactType);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char valueName[] = "top.value";
    vpiHandle value = vpi_handle_by_name(valueName, nullptr);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(vpi_get(vpiType, value), testCase.exactType);
    EXPECT_EQ(vpi_get(vpiScalar, value), testCase.scalar);
    EXPECT_EQ(vpi_get(vpiVector, value), testCase.vector);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);

    EXPECT_EQ(vpi_release_handle(value), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, PhysicalArrayAndPackedPropertiesFollowImageShape) {
  auto start = [](Fixture &fixture) {
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    EXPECT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    return context;
  };
  char name[] = "top.value";

  // One unpacked dimension is an IEEE 1364 memory.  Its selected variable is
  // also reported through the deprecated vpiArray compatibility property.
  Fixture oneDimension;
  oneDimension.database = makeVPITypedArrayDatabase(
      vpiLogicTypespec, TALOS_RT_DESIGN_SEMANTIC_LOGIC, 1,
      TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE);
  talos_rt_context *context = start(oneDimension);
  ASSERT_NE(context, nullptr);
  vpiHandle root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(vpi_get(vpiArray, root), 0);
  EXPECT_EQ(vpi_get(vpiIsMemory, root), 1);
  EXPECT_EQ(vpi_get(vpiArrayType, root), vpiStaticArray);
  vpiHandle member = vpi_handle_by_index(root, 0);
  ASSERT_NE(member, nullptr);
  EXPECT_EQ(vpi_get(vpiArray, member), 1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(member), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);

  // A multidimensional array is not a legacy memory; selecting its leftmost
  // dimension leaves a one-dimensional vpiRegArray that is one.
  Fixture multidimensional;
  multidimensional.database = makeVPIIndexedDatabase(
      1, 0, 2, 0, vpiRegArray, TALOS_RT_DESIGN_RECORD_STORAGE, false);
  context = start(multidimensional);
  ASSERT_NE(context, nullptr);
  root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(vpi_get(vpiArray, root), 0);
  EXPECT_EQ(vpi_get(vpiIsMemory, root), 0);
  EXPECT_EQ(vpi_get(vpiArrayType, root), vpiStaticArray);
  vpiHandle row = vpi_handle_by_index(root, 1);
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(vpi_get(vpiType, row), vpiRegArray);
  EXPECT_EQ(vpi_get(vpiArray, row), 1);
  EXPECT_EQ(vpi_get(vpiIsMemory, row), 1);
  EXPECT_EQ(vpi_get(vpiArrayType, row), vpiStaticArray);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(row), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);

  // In current IEEE 1800 mode vpiArray is membership provenance, not a
  // synonym for having an unpacked physical type.  Ordinary non-members with
  // no physical type therefore return false without an image lookup error.
  Fixture ordinaryModule;
  ordinaryModule.database = makeDatabase();
  context = start(ordinaryModule);
  ASSERT_NE(context, nullptr);
  char rootName[] = "$root";
  vpiHandle module = vpi_handle_by_name(rootName, nullptr);
  ASSERT_NE(module, nullptr);
  EXPECT_EQ(vpi_get(vpiType, module), vpiModule);
  EXPECT_EQ(vpi_get(vpiArray, module), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);

  struct PackedCase {
    VPIShapeType shape;
    uint32_t exactType;
    bool packed;
  };
  constexpr PackedCase packedCases[]{
      {VPIShapeType::PackedArrayOneBit, vpiPackedArrayVar, true},
      {VPIShapeType::PackedStructOneBit, vpiStructVar, true},
      {VPIShapeType::PackedUnionOneBit, vpiUnionVar, true},
      {VPIShapeType::BasicVector, vpiEnumVar, true},
      {VPIShapeType::UnpackedStruct, vpiStructVar, false},
      {VPIShapeType::UnpackedUnion, vpiUnionVar, false},
  };
  for (const PackedCase &testCase : packedCases) {
    SCOPED_TRACE(testCase.exactType);
    Fixture packedFixture;
    packedFixture.database =
        makeVPIShapeDatabase(testCase.shape, testCase.exactType);
    context = start(packedFixture);
    ASSERT_NE(context, nullptr);
    root = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(root, nullptr);
    ASSERT_NE(talos::reflection::findVPIProperty(testCase.exactType, vpiPacked),
              nullptr);
    EXPECT_EQ(vpi_get(vpiPacked, root), testCase.packed);
    if (testCase.exactType == vpiPackedArrayVar) {
      EXPECT_EQ(vpi_get(vpiArray, root), 0);
    }
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(root), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, PhysicalVariableRandomizationPropertiesHaveExactDefault) {
  // These are exactly the physical variable kinds in the generated
  // RandomizationTypeObjects/OrdinaryVariablePropertyObjects intersection.
  // TypespecMember rand/randc values are covered separately by semantic-edge
  // tests; the physical image currently represents none of those fields.
  constexpr uint32_t variableTypes[]{
      vpiShortRealVar,        vpiRealVar,    vpiByteVar,
      vpiShortIntVar,         vpiIntVar,     vpiLongIntVar,
      vpiIntegerVar,          vpiTimeVar,    vpiRegArray,
      vpiPackedArrayVar,      vpiBitVar,     vpiReg,
      vpiStructVar,           vpiUnionVar,   vpiEnumVar,
      vpiStringVar,           vpiChandleVar, vpiClassVar,
      vpiVirtualInterfaceVar, vpiRegBit,
  };
  char name[] = "top.value";
  for (uint32_t exactType : variableTypes) {
    SCOPED_TRACE(exactType);
    ASSERT_NE(talos::reflection::findVPIProperty(exactType, vpiRandType),
              nullptr);
    ASSERT_NE(talos::reflection::findVPIProperty(exactType, vpiIsRandomized),
              nullptr);
    Fixture fixture;
    fixture.database =
        makeVPIShapeDatabase(VPIShapeType::BasicScalar, exactType);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    vpiHandle variable = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(variable, nullptr);
    EXPECT_EQ(vpi_get(vpiRandType, variable), vpiNotRand);
    EXPECT_EQ(vpi_get(vpiIsRandomized, variable), 0);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(variable), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, IndexedAndMultiIndexedQueriesPreserveDeclaredIndicesAndValues) {
  Fixture fixture;
  fixture.database = makeVPIIndexedDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  auto integerValue = [](vpiHandle handle) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(handle, &value);
    return value.value.integer;
  };
  auto release = [](vpiHandle handle) {
    if (handle) {
      EXPECT_EQ(vpi_release_handle(handle), 1);
    }
  };

  char name[] = "top.value";
  vpiHandle root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_EQ(vpi_get(vpiType, root), vpiRegArray);
  EXPECT_EQ(vpi_get(vpiSize, root), 2);
  EXPECT_EQ(vpi_get(vpiArrayMember, root), 0);
  EXPECT_EQ(vpi_get(vpiConstantSelect, root), 1);
  EXPECT_EQ(vpi_get(vpiSigned, root), 0);
  EXPECT_EQ(vpi_get(vpiScalar, root), 0);
  EXPECT_EQ(vpi_get(vpiVector, root), 1);
  vpiHandle rootLeft = vpi_handle(vpiLeftRange, root);
  vpiHandle rootRight = vpi_handle(vpiRightRange, root);
  ASSERT_NE(rootLeft, nullptr);
  ASSERT_NE(rootRight, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, rootLeft), 64);
  EXPECT_EQ(vpi_get(vpiConstType, rootLeft), vpiIntConst);
  EXPECT_EQ(integerValue(rootLeft), 0);
  EXPECT_EQ(integerValue(rootRight), 1);
  release(rootLeft);
  release(rootRight);
  // IEEE 1800-2023 37.17 detail 11: a whole unpacked array has no value
  // property, so vpi_put_value refuses it like vpi_get_value does.
  s_vpi_vecval vector[]{{0, 0}};
  s_vpi_value write{};
  write.format = vpiVectorVal;
  write.value.vector = vector;
  EXPECT_EQ(vpi_put_value(root, &write, nullptr, vpiNoDelay), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  // Read-only indexed inspection must stay on the generated tier-1 state
  // planes and must not mark the schedule deoptimized.
  SchedulePlanState scheduleState;
  std::vector<uint8_t> planValue((fixture.execution.state_bit_count + 7) / 8,
                                 0);
  std::vector<uint8_t> planUnknown(planValue.size(), 0);
  planValue[0] = 0xa5;
  talos_rt_native_schedule_plan plan{};
  plan.size = sizeof(plan);
  plan.graph_layout_checksum = fixture.execution.checksum;
  plan.mutable_state = &scheduleState;
  plan.mutable_state_size = sizeof(scheduleState);
  plan.actor_capacity = scheduleState.actors.size();
  plan.flags = TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE;
  plan.state_value = planValue.data();
  plan.state_unknown = planUnknown.data();
  plan.state_bit_count = fixture.execution.state_bit_count;
  plan.bind = planBind;
  plan.run = planRun;
  plan.fallback_snapshot = planSnapshot;
  ASSERT_EQ(talos_rt_v1_scheduler_install_aot(context, &plan), TALOS_RT_OK);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);

  vpiHandle outer0 = vpi_handle_by_index(root, 0);
  ASSERT_NE(outer0, nullptr);
  EXPECT_EQ(vpi_get(vpiType, outer0), vpiReg);
  EXPECT_EQ(vpi_get(vpiSize, outer0), 4);
  EXPECT_EQ(vpi_get(vpiArrayMember, outer0), 1);
  EXPECT_EQ(vpi_get(vpiConstantSelect, outer0), 1);
  EXPECT_EQ(vpi_get(vpiSigned, outer0), 0);
  EXPECT_EQ(vpi_get(vpiScalar, outer0), 0);
  EXPECT_EQ(vpi_get(vpiVector, outer0), 1);
  EXPECT_STREQ(vpi_get_str(vpiFullName, outer0), "top.value[0]");
  EXPECT_EQ(integerValue(outer0), 5);
  vpiHandle packedLeft = vpi_handle(vpiLeftRange, outer0);
  vpiHandle packedRight = vpi_handle(vpiRightRange, outer0);
  ASSERT_NE(packedLeft, nullptr);
  ASSERT_NE(packedRight, nullptr);
  EXPECT_EQ(integerValue(packedLeft), 7);
  EXPECT_EQ(integerValue(packedRight), 4);
  release(packedLeft);
  release(packedRight);

  vpiHandle bit04 = vpi_handle_by_index(outer0, 4);
  vpiHandle bit07 = vpi_handle_by_index(outer0, 7);
  ASSERT_NE(bit04, nullptr);
  ASSERT_NE(bit07, nullptr);
  EXPECT_EQ(vpi_get(vpiType, bit04), vpiRegBit);
  EXPECT_EQ(vpi_get(vpiArrayMember, bit04), 0);
  EXPECT_EQ(vpi_get(vpiConstantSelect, bit04), 1);
  EXPECT_EQ(vpi_get(vpiSigned, bit04), 0);
  EXPECT_EQ(integerValue(bit04), 1);
  EXPECT_EQ(integerValue(bit07), 0);
  EXPECT_STREQ(vpi_get_str(vpiFullName, bit04), "top.value[0][4]");

  PLI_INT32 multiIndices[]{1, 7};
  vpiHandle multi = vpi_handle_by_multi_index(root, 2, multiIndices);
  ASSERT_NE(multi, nullptr);
  EXPECT_EQ(vpi_get(vpiType, multi), vpiRegBit);
  EXPECT_EQ(vpi_get(vpiAllocScheme, multi), vpiOtherScheme);
  EXPECT_EQ(integerValue(multi), 1);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_STREQ(vpi_get_str(vpiFullName, multi), "top.value[1][7]");

  vpiHandle lastIndex = vpi_handle(vpiIndex, multi);
  ASSERT_NE(lastIndex, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, lastIndex), 64);
  EXPECT_EQ(vpi_get(vpiConstType, lastIndex), vpiIntConst);
  EXPECT_EQ(integerValue(lastIndex), 7);

  vpiHandle indices = vpi_iterate(vpiIndex, multi);
  ASSERT_NE(indices, nullptr);
  EXPECT_EQ(vpi_get(vpiIteratorType, indices), vpiIndex);
  vpiHandle indexUse = vpi_handle(vpiUse, indices);
  ASSERT_NE(indexUse, nullptr);
  EXPECT_EQ(vpi_compare_objects(indexUse, multi), 1);
  release(indexUse);
  vpiHandle packedIndex = vpi_scan(indices);
  vpiHandle unpackedIndex = vpi_scan(indices);
  ASSERT_NE(packedIndex, nullptr);
  ASSERT_NE(unpackedIndex, nullptr);
  EXPECT_EQ(vpi_compare_objects(lastIndex, packedIndex), 1);
  EXPECT_EQ(integerValue(packedIndex), 7);
  EXPECT_EQ(integerValue(unpackedIndex), 1);
  EXPECT_EQ(vpi_scan(indices), nullptr);
  release(packedIndex);
  release(unpackedIndex);
  release(lastIndex);

  vpiHandle packedParent = vpi_handle(vpiParent, multi);
  ASSERT_NE(packedParent, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, packedParent), "top.value[1]");
  EXPECT_EQ(integerValue(packedParent), 10);
  vpiHandle arrayParent = vpi_handle(vpiParent, packedParent);
  ASSERT_NE(arrayParent, nullptr);
  EXPECT_EQ(vpi_compare_objects(arrayParent, root), 1);

  EXPECT_EQ(vpi_handle_by_index(root, -1), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_handle_by_index(root, 2), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_handle_by_index(outer0, 3), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_handle_by_multi_index(root, 0, multiIndices), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_handle_by_multi_index(root, 1, nullptr), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  // Derived selections own their complete recipe and remain valid after the
  // base handle is released.
  EXPECT_EQ(vpi_release_handle(root), 1);
  root = nullptr;
  EXPECT_EQ(integerValue(multi), 1);

  for (vpiHandle handle :
       {arrayParent, packedParent, multi, bit07, bit04, outer0})
    release(handle);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, IndexedQueriesHandleCrossLimbWindowsAndPortBitContracts) {
  {
    Fixture fixture;
    fixture.database = makeVPIIndexedDatabase(0, 4, 12, 0);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle root = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(root, nullptr);
    // A whole unpacked array has no VPI value property (IEEE 1800-2023 37.17
    // detail 11), so the runtime seeds element 4, which spans flattened bits
    // 52..64 across the limb boundary.
    talos_rt_design_cursor_v1 cursor{};
    ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                        reinterpret_cast<const uint8_t *>(name),
                                        sizeof(name) - 1, &cursor),
              TALOS_RT_OK);
    auto seedWindow = [&](uint64_t value, uint64_t unknown) {
      std::array<uint64_t, 2> valuePlane{{value << 52, value >> 12}};
      std::array<uint64_t, 2> unknownPlane{{unknown << 52, unknown >> 12}};
      return talos_rt_v1_design_write(context, cursor, valuePlane.data(),
                                      unknownPlane.data(), 65);
    };
    ASSERT_EQ(seedWindow(0x1555, 0), TALOS_RT_OK);

    vpiHandle window = vpi_handle_by_index(root, 4);
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(vpi_get(vpiSize, window), 13);
    s_vpi_value read{};
    read.format = vpiIntVal;
    vpi_get_value(window, &read);
    EXPECT_EQ(read.value.integer, 0x1555);
    // 10xz101010101: x is unknown with value 0, z unknown with value 1.
    ASSERT_EQ(seedWindow(0x1355, 0x600), TALOS_RT_OK);
    read = {};
    read.format = vpiBinStrVal;
    vpi_get_value(window, &read);
    ASSERT_NE(read.value.str, nullptr);
    EXPECT_STREQ(reinterpret_cast<char *>(read.value.str), "10xz101010101");
    PLI_INT32 indices[]{4, 12};
    vpiHandle topBit = vpi_handle_by_multi_index(root, 2, indices);
    ASSERT_NE(topBit, nullptr);
    read = {};
    read.format = vpiIntVal;
    vpi_get_value(topBit, &read);
    EXPECT_EQ(read.value.integer, 1);
    EXPECT_EQ(vpi_release_handle(topBit), 1);
    EXPECT_EQ(vpi_release_handle(window), 1);
    EXPECT_EQ(vpi_release_handle(root), 1);
    talos_rt_v1_context_destroy(context);
  }

  {
    Fixture fixture;
    fixture.database = makeVPIPortDatabase();
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle port = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(port, nullptr);
    EXPECT_EQ(vpi_get(vpiType, port), vpiPort);
    vpiHandle bit = vpi_handle_by_index(port, 7);
    ASSERT_NE(bit, nullptr);
    EXPECT_EQ(vpi_get(vpiType, bit), vpiPortBit);
    EXPECT_EQ(vpi_get_str(vpiName, bit), nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, bit), "top.value[7]");
    EXPECT_EQ(vpi_handle(vpiIndex, bit), nullptr);
    vpiHandle parent = vpi_handle(vpiParent, bit);
    ASSERT_NE(parent, nullptr);
    EXPECT_EQ(vpi_compare_objects(parent, port), 1);
    EXPECT_EQ(vpi_release_handle(parent), 1);
    EXPECT_EQ(vpi_release_handle(bit), 1);
    EXPECT_EQ(vpi_release_handle(port), 1);
    talos_rt_v1_context_destroy(context);
  }

  struct NetCase {
    uint32_t rootType;
    uint32_t elementType;
  };
  constexpr NetCase netCases[]{{vpiNetArray, vpiNet}};
  for (const NetCase &testCase : netCases) {
    Fixture fixture;
    fixture.database = makeVPIIndexedDatabase(0, 1, 7, 4, testCase.rootType,
                                              TALOS_RT_DESIGN_RECORD_NET);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle root = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(vpi_get(vpiType, root), testCase.rootType);
    vpiHandle element = vpi_handle_by_index(root, 0);
    ASSERT_NE(element, nullptr);
    EXPECT_EQ(vpi_get(vpiType, element), testCase.elementType);
    vpiHandle indices = vpi_iterate(vpiIndex, element);
    ASSERT_NE(indices, nullptr);
    vpiHandle indexUse = vpi_handle(vpiUse, indices);
    ASSERT_NE(indexUse, nullptr);
    EXPECT_EQ(vpi_compare_objects(indexUse, element), 1);
    EXPECT_EQ(vpi_release_handle(indexUse), 1);
    vpiHandle elementIndex = vpi_scan(indices);
    ASSERT_NE(elementIndex, nullptr);
    s_vpi_value indexValue{};
    indexValue.format = vpiIntVal;
    vpi_get_value(elementIndex, &indexValue);
    EXPECT_EQ(indexValue.value.integer, 0);
    EXPECT_EQ(vpi_release_handle(elementIndex), 1);
    EXPECT_EQ(vpi_scan(indices), nullptr);
    vpiHandle bit = vpi_handle_by_index(element, 7);
    ASSERT_NE(bit, nullptr);
    EXPECT_EQ(vpi_get(vpiType, bit), vpiNetBit);
    EXPECT_EQ(vpi_release_handle(bit), 1);
    EXPECT_EQ(vpi_release_handle(element), 1);
    EXPECT_EQ(vpi_release_handle(root), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, IndexedQueriesPreserveNegativeAscendingAndDescendingBounds) {
  Fixture fixture;
  fixture.database = makeVPIIndexedDatabase(-2, -1, -3, -6);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  // A whole unpacked array has no VPI value property (IEEE 1800-2023 37.17
  // detail 11), so the runtime seeds flattened bit 0, value[-2][-6].
  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                      reinterpret_cast<const uint8_t *>(name),
                                      sizeof(name) - 1, &cursor),
            TALOS_RT_OK);
  uint64_t value = 1, unknown = 0;
  ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &value, &unknown, 8),
            TALOS_RT_OK);
  PLI_INT32 indices[]{-2, -6};
  vpiHandle bit = vpi_handle_by_multi_index(root, 2, indices);
  ASSERT_NE(bit, nullptr);
  s_vpi_value read{};
  read.format = vpiIntVal;
  vpi_get_value(bit, &read);
  EXPECT_EQ(read.value.integer, 1);
  vpiHandle index = vpi_handle(vpiIndex, bit);
  ASSERT_NE(index, nullptr);
  read = {};
  read.format = vpiIntVal;
  vpi_get_value(index, &read);
  EXPECT_EQ(read.value.integer, -6);
  EXPECT_EQ(vpi_release_handle(index), 1);
  EXPECT_EQ(vpi_release_handle(bit), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, IndexedQueriesCountRemainingMultidimensionalUnpackedElements) {
  Fixture fixture;
  fixture.database = makeVPIIndexedDatabase(
      1, 0, 2, 0, vpiRegArray, TALOS_RT_DESIGN_RECORD_STORAGE, false);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, root), 6);
  vpiHandle row = vpi_handle_by_index(root, 1);
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(vpi_get(vpiType, row), vpiRegArray);
  EXPECT_EQ(vpi_get(vpiSize, row), 3);
  vpiHandle element = vpi_handle_by_index(row, 2);
  ASSERT_NE(element, nullptr);
  EXPECT_EQ(vpi_get(vpiType, element), vpiReg);
  EXPECT_EQ(vpi_get(vpiArrayMember, element), 1);
  EXPECT_EQ(vpi_release_handle(element), 1);
  EXPECT_EQ(vpi_release_handle(row), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ArrayValueQueryUsesLRMMultidimensionalOrderAndUserStorage) {
  Fixture fixture;
  fixture.database = makeVPIIndexedDatabase(
      2, 0, 3, 5, vpiRegArray, TALOS_RT_DESIGN_RECORD_STORAGE, false);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  // Internal planes encode IEEE A/B as value=A^B and unknown=B.
  constexpr uint16_t aval = 0b101101011;
  constexpr uint16_t bval = 0b010001100;
  context->stateValue[0] = 0;
  context->stateUnknown[0] = 0;
  SchedulePlanState scheduleState;
  std::vector<uint8_t> planValue((fixture.execution.state_bit_count + 7) / 8,
                                 0);
  std::vector<uint8_t> planUnknown(planValue.size(), 0);
  planValue[0] = static_cast<uint8_t>(aval ^ bval);
  planValue[1] = static_cast<uint8_t>((aval ^ bval) >> 8);
  planUnknown[0] = static_cast<uint8_t>(bval);
  planUnknown[1] = static_cast<uint8_t>(bval >> 8);
  talos_rt_native_schedule_plan plan{};
  plan.size = sizeof(plan);
  plan.graph_layout_checksum = fixture.execution.checksum;
  plan.mutable_state = &scheduleState;
  plan.mutable_state_size = sizeof(scheduleState);
  plan.actor_capacity = scheduleState.actors.size();
  plan.flags = TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE;
  plan.state_value = planValue.data();
  plan.state_unknown = planUnknown.data();
  plan.state_bit_count = fixture.execution.state_bit_count;
  plan.bind = planBind;
  plan.run = planRun;
  plan.fallback_snapshot = planSnapshot;
  ASSERT_EQ(talos_rt_v1_scheduler_install_aot(context, &plan), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  PLI_INT32 start[]{1, 4};
  std::array<PLI_BYTE8, 10> storage{};
  s_vpi_arrayvalue values{};
  values.format = vpiRawFourStateVal;
  values.flags = vpiUserAllocFlag;
  values.value.rawvals = storage.data();
  vpi_get_value_array(root, &values, start, 5);
  ASSERT_EQ(values.value.rawvals, storage.data());
  for (size_t index = 0; index != 5; ++index) {
    const size_t physical = 4 + index;
    EXPECT_EQ(storage[index * 2], (aval >> physical) & 1) << index;
    EXPECT_EQ(storage[index * 2 + 1], (bval >> physical) & 1) << index;
  }
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->nativeScheduleDirtyRootsPresent);

  vpiHandle row = vpi_handle_by_index(root, 1);
  ASSERT_NE(row, nullptr);
  PLI_INT32 rowStart[]{4};
  values = {};
  values.format = vpiRawTwoStateVal;
  vpi_get_value_array(row, &values, rowStart, 2);
  ASSERT_NE(values.value.rawvals, nullptr);
  EXPECT_EQ(values.value.rawvals[0], (aval >> 4) & 1);
  EXPECT_EQ(values.value.rawvals[1], (aval >> 5) & 1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(row), 1);
  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ArrayValueQuerySupportsAllNineLRMFormats) {
  auto run = [](uint32_t publicTypespec, uint32_t semanticKind, uint64_t width,
                uint32_t semanticFlags, bool isSigned, uint32_t format,
                const std::array<uint64_t, 3> &bits, auto check) {
    SCOPED_TRACE(format);
    ASSERT_EQ(isSigned, (semanticFlags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0);
    Fixture fixture;
    const size_t count = std::min<size_t>(bits.size(), 65 / width);
    fixture.database = makeVPITypedArrayDatabase(
        publicTypespec, semanticKind, width, semanticFlags, vpiRegArray,
        TALOS_RT_DESIGN_RECORD_STORAGE, count);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    std::fill(context->stateUnknown.begin(), context->stateUnknown.end(), 0);
    for (size_t element = 0; element != count; ++element)
      for (uint64_t bit = 0; bit != width; ++bit)
        if ((bits[element] & (uint64_t{1} << bit)) != 0)
          context->stateValue[(element * width + bit) / 64] |=
              uint64_t{1} << ((element * width + bit) % 64);
    char name[] = "top.value";
    vpiHandle root = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(context->stateValue[0] & bits[0], bits[0]);
    PLI_INT32 start[]{0};
    s_vpi_arrayvalue values{};
    values.format = format;
    vpi_get_value_array(root, &values, start, count);
    ASSERT_NE(values.value.rawvals, nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    check(values);
    EXPECT_EQ(vpi_release_handle(root), 1);
    talos_rt_v1_context_destroy(context);
  };

  run(vpiIntTypespec, TALOS_RT_DESIGN_SEMANTIC_INT, 32,
      TALOS_RT_DESIGN_SEMANTIC_SIGNED, true, vpiIntVal,
      {1, UINT32_C(0xffffffff), UINT32_C(0x80000000)},
      [](const s_vpi_arrayvalue &values) {
        EXPECT_EQ(values.value.integers[0], 1);
        EXPECT_EQ(values.value.integers[1], -1);
      });
  run(vpiByteTypespec, TALOS_RT_DESIGN_SEMANTIC_BYTE, 8,
      TALOS_RT_DESIGN_SEMANTIC_SIGNED, true, vpiShortIntVal,
      {UINT8_C(0x80), UINT8_C(0x7f), UINT8_C(0xff)},
      [](const s_vpi_arrayvalue &values) {
        EXPECT_EQ(values.value.shortints[0], -128);
        EXPECT_EQ(values.value.shortints[1], 127);
        EXPECT_EQ(values.value.shortints[2], -1);
      });
  run(vpiLongIntTypespec, TALOS_RT_DESIGN_SEMANTIC_LONG_INT, 64,
      TALOS_RT_DESIGN_SEMANTIC_SIGNED, true, vpiLongIntVal,
      {1, UINT64_MAX, UINT64_C(0x8000000000000000)},
      [](const s_vpi_arrayvalue &values) {
        EXPECT_EQ(values.value.longints[0], 1);
      });
  run(vpiTimeTypespec, TALOS_RT_DESIGN_SEMANTIC_TIME, 64,
      TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE, false, vpiTimeVal,
      {1, UINT64_C(0x123456789abcdef0), UINT64_MAX},
      [](const s_vpi_arrayvalue &values) {
        EXPECT_EQ(values.value.times[0].type, vpiSimTime);
      });

  const std::array<double, 3> reals{{1.5, -0.25, 1234.0}};
  std::array<uint64_t, 3> realBits{};
  std::memcpy(realBits.data(), reals.data(), sizeof(reals));
  run(vpiRealTypespec, TALOS_RT_DESIGN_SEMANTIC_REAL, 64, 0, false, vpiRealVal,
      realBits, [&](const s_vpi_arrayvalue &values) {
        EXPECT_DOUBLE_EQ(values.value.reals[0], reals[0]);
      });
  const std::array<float, 3> shortReals{{1.5F, -0.25F, 1234.0F}};
  std::array<uint32_t, 3> shortRealBits{};
  std::memcpy(shortRealBits.data(), shortReals.data(), sizeof(shortReals));
  run(vpiShortRealTypespec, TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL, 32, 0, false,
      vpiShortRealVal, {shortRealBits[0], shortRealBits[1], shortRealBits[2]},
      [&](const s_vpi_arrayvalue &values) {
        for (size_t index = 0; index != 2; ++index)
          EXPECT_FLOAT_EQ(values.value.shortreals[index], shortReals[index]);
      });

  // The three fixed bit-stream formats are also covered by a non-word width.
  for (uint32_t format :
       {vpiVectorVal, vpiRawTwoStateVal, vpiRawFourStateVal}) {
    SCOPED_TRACE(format);
    run(vpiLogicTypespec, TALOS_RT_DESIGN_SEMANTIC_LOGIC, 37,
        TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE, false, format,
        {UINT64_C(0x1fffffffff), UINT64_C(0x123456789), 0},
        [format](const s_vpi_arrayvalue &values) {
          if (format == vpiVectorVal) {
            EXPECT_EQ(values.value.vectors[0].aval, UINT32_MAX);
            EXPECT_EQ(values.value.vectors[1].aval, 0x1fU);
          } else {
            EXPECT_EQ(static_cast<uint8_t>(values.value.rawvals[0]), 0xffU);
            EXPECT_EQ(static_cast<uint8_t>(values.value.rawvals[4]), 0x1fU);
          }
        });
  }
}

TEST(VPI, ArrayValueQueryRejectsInvalidRequestsWithoutChangingSchedulerTier) {
  Fixture fixture;
  fixture.database = makeVPITypedArrayDatabase(
      vpiLogicTypespec, TALOS_RT_DESIGN_SEMANTIC_LOGIC, 4,
      TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle root = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(root, nullptr);
  PLI_INT32 start[]{0};
  s_vpi_arrayvalue values{};
  values.format = vpiStringVal;
  values.value.rawvals = reinterpret_cast<PLI_BYTE8 *>(uintptr_t{1});
  vpi_get_value_array(root, &values, start, 1);
  EXPECT_EQ(values.value.rawvals, nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  values = {};
  values.format = vpiVectorVal;
  values.flags = vpiUserAllocFlag;
  vpi_get_value_array(root, &values, start, 1);
  EXPECT_EQ(values.value.rawvals, nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  values = {};
  values.format = vpiVectorVal;
  vpi_get_value_array(root, &values, nullptr, 1);
  EXPECT_EQ(values.value.rawvals, nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  values = {};
  values.format = vpiVectorVal;
  vpi_get_value_array(root, &values, start, 0);
  EXPECT_EQ(values.value.rawvals, nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  values = {};
  values.format = vpiVectorVal;
  values.flags = 1;
  vpi_get_value_array(root, &values, start, 1);
  EXPECT_EQ(values.value.rawvals, nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  start[0] = 2;
  values = {};
  values.format = vpiVectorVal;
  vpi_get_value_array(root, &values, start, 2);
  EXPECT_EQ(values.value.rawvals, nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_FALSE(context->nativeScheduleDirtyRootsPresent);

  EXPECT_EQ(vpi_release_handle(root), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, IndexedQueriesRejectNonIntegralFlattenedStorage) {
  constexpr uint32_t nonIntegralKinds[]{
      vpiClassVar,     vpiChandleVar, vpiVirtualInterfaceVar, vpiRealVar,
      vpiShortRealVar, vpiRealNet,    vpiShortRealNet};
  for (uint32_t exactType : nonIntegralKinds) {
    SCOPED_TRACE(exactType);
    Fixture fixture;
    fixture.database =
        makeVPIShapeDatabase(VPIShapeType::BasicVector, exactType);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle value = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(vpi_handle_by_index(value, 0), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(value), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, IndexedQueriesRejectIndicesOnPartialOrdinaryPackedValues) {
  struct TestCase {
    uint32_t exactType;
    uint32_t recordKind;
  };
  constexpr TestCase testCases[]{
      {vpiReg, TALOS_RT_DESIGN_RECORD_STORAGE},
      {vpiNet, TALOS_RT_DESIGN_RECORD_NET},
  };
  for (const TestCase &testCase : testCases) {
    SCOPED_TRACE(testCase.exactType);
    Fixture fixture;
    fixture.database = makeVPIIndexedDatabase(
        0, 1, 7, 4, testCase.exactType, testCase.recordKind, true, false, true);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle root = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(root, nullptr);
    vpiHandle partial = vpi_handle_by_index(root, 0);
    ASSERT_NE(partial, nullptr);
    EXPECT_EQ(vpi_get(vpiType, partial), testCase.exactType);
    EXPECT_EQ(vpi_get(vpiArrayMember, partial), 0);
    EXPECT_EQ(vpi_handle(vpiIndex, partial), nullptr);
    EXPECT_EQ(vpi_iterate(vpiIndex, partial), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(partial), 1);
    EXPECT_EQ(vpi_release_handle(root), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, TraversesLazyTypespecRangesElementsMembersAndEnumBase) {
  Fixture fixture;
  fixture.database = makeSemanticTraversalDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  auto integerValue = [](vpiHandle handle) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(handle, &value);
    return value.value.integer;
  };
  auto release = [](vpiHandle handle) {
    if (handle) {
      EXPECT_EQ(vpi_release_handle(handle), 1);
    }
  };

  char name[] = "top.value";
  vpiHandle object = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(object, nullptr);
  vpiHandle array = vpi_handle(vpiTypespec, object);
  ASSERT_NE(array, nullptr);
  EXPECT_EQ(vpi_get(vpiType, array), vpiArrayTypespec);
  EXPECT_EQ(vpi_get(vpiAllocScheme, array), vpiOtherScheme);
  EXPECT_EQ(vpi_get(vpiArrayType, array), vpiStaticArray);
  EXPECT_EQ(vpi_get_str(vpiName, array), nullptr);
  vpiHandle instance = vpi_handle(vpiInstance, array);
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(vpi_get(vpiType, instance), vpiModule);
  EXPECT_STREQ(vpi_get_str(vpiName, instance), "top");
  release(instance);

  vpiHandle ranges = vpi_iterate(vpiRange, array);
  ASSERT_NE(ranges, nullptr);
  EXPECT_EQ(vpi_get(vpiIteratorType, ranges), vpiRange);
  vpiHandle use = vpi_handle(vpiUse, ranges);
  ASSERT_NE(use, nullptr);
  EXPECT_EQ(vpi_compare_objects(use, array), 1);
  release(use);

  vpiHandle outerRange = vpi_scan(ranges);
  ASSERT_NE(outerRange, nullptr);
  EXPECT_EQ(vpi_get(vpiType, outerRange), vpiRange);
  EXPECT_EQ(vpi_get(vpiAllocScheme, outerRange), vpiOtherScheme);
  EXPECT_EQ(vpi_get(vpiSize, outerRange), 4);
  vpiHandle left = vpi_handle(vpiLeftRange, outerRange);
  vpiHandle right = vpi_handle(vpiRightRange, outerRange);
  ASSERT_NE(left, nullptr);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(vpi_get(vpiAllocScheme, left), vpiOtherScheme);
  EXPECT_EQ(integerValue(left), 3);
  EXPECT_EQ(integerValue(right), 0);
  release(left);
  release(right);
  release(outerRange);

  for (unsigned dimension = 0; dimension != 3; ++dimension) {
    vpiHandle emptyRange = vpi_scan(ranges);
    ASSERT_NE(emptyRange, nullptr);
    EXPECT_EQ(vpi_get(vpiSize, emptyRange), 0);
    EXPECT_EQ(vpi_handle(vpiLeftRange, emptyRange), nullptr);
    EXPECT_EQ(vpi_handle(vpiRightRange, emptyRange), nullptr);
    release(emptyRange);
  }
  EXPECT_EQ(vpi_scan(ranges), nullptr);

  vpiHandle dynamic = vpi_handle(vpiElemTypespec, array);
  ASSERT_NE(dynamic, nullptr);
  EXPECT_EQ(vpi_get(vpiType, dynamic), vpiArrayTypespec);
  EXPECT_EQ(vpi_get(vpiArrayType, dynamic), vpiDynamicArray);
  vpiHandle associative = vpi_handle(vpiElemTypespec, dynamic);
  ASSERT_NE(associative, nullptr);
  EXPECT_EQ(vpi_get(vpiType, associative), vpiArrayTypespec);
  EXPECT_EQ(vpi_get(vpiArrayType, associative), vpiAssocArray);
  EXPECT_EQ(vpi_handle(vpiLeftRange, associative), nullptr);
  vpiHandle indexType = vpi_handle(vpiIndexTypespec, associative);
  ASSERT_NE(indexType, nullptr);
  EXPECT_EQ(vpi_get(vpiType, indexType), vpiStringTypespec);
  release(indexType);
  vpiHandle queue = vpi_handle(vpiElemTypespec, associative);
  ASSERT_NE(queue, nullptr);
  EXPECT_EQ(vpi_get(vpiType, queue), vpiArrayTypespec);
  EXPECT_EQ(vpi_get(vpiArrayType, queue), vpiQueueArray);
  vpiHandle packed = vpi_handle(vpiElemTypespec, queue);
  ASSERT_NE(packed, nullptr);
  EXPECT_EQ(vpi_get(vpiType, packed), vpiPackedArrayTypespec);
  EXPECT_EQ(vpi_get(vpiVector, packed), 1);
  left = vpi_handle(vpiLeftRange, packed);
  right = vpi_handle(vpiRightRange, packed);
  ASSERT_NE(left, nullptr);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(integerValue(left), 7);
  EXPECT_EQ(integerValue(right), 4);
  release(left);
  release(right);

  vpiHandle structure = vpi_handle(vpiElemTypespec, packed);
  ASSERT_NE(structure, nullptr);
  EXPECT_EQ(vpi_get(vpiType, structure), vpiStructTypespec);
  EXPECT_EQ(vpi_get(vpiPacked, structure), 1);
  EXPECT_EQ(vpi_handle(vpiElemTypespec, structure), nullptr);
  vpiHandle members = vpi_iterate(vpiTypespecMember, structure);
  ASSERT_NE(members, nullptr);

  vpiHandle member = vpi_scan(members);
  ASSERT_NE(member, nullptr);
  EXPECT_EQ(vpi_get(vpiType, member), vpiTypespecMember);
  EXPECT_STREQ(vpi_get_str(vpiName, member), "logic");
  EXPECT_EQ(vpi_get(vpiRandType, member), vpiRand);
  vpiHandle memberType = vpi_handle(vpiTypespec, member);
  ASSERT_NE(memberType, nullptr);
  EXPECT_EQ(vpi_get(vpiType, memberType), vpiLogicTypespec);
  EXPECT_EQ(vpi_get(vpiVector, memberType), 0);
  EXPECT_EQ(vpi_iterate(vpiRange, memberType), nullptr);
  release(memberType);
  release(member);

  member = vpi_scan(members);
  ASSERT_NE(member, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiName, member), "value");
  EXPECT_EQ(vpi_get(vpiRandType, member), vpiRandC);
  memberType = vpi_handle(vpiTypespec, member);
  ASSERT_NE(memberType, nullptr);
  EXPECT_EQ(vpi_get(vpiType, memberType), vpiEnumTypespec);
  vpiHandle base = vpi_handle(vpiBaseTypespec, memberType);
  ASSERT_NE(base, nullptr);
  EXPECT_EQ(vpi_get(vpiType, base), vpiBitTypespec);
  EXPECT_EQ(vpi_handle(vpiElemTypespec, base), nullptr);
  release(base);
  release(memberType);
  release(member);
  EXPECT_EQ(vpi_scan(members), nullptr);

  release(structure);
  release(packed);
  release(queue);
  release(associative);
  release(dynamic);
  release(array);
  release(object);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, WildcardAssociativeTypespecHasNoIndexTypespec) {
  Fixture fixture;
  fixture.database = makeSemanticTraversalDatabase(true);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle object = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(object, nullptr);
  vpiHandle outer = vpi_handle(vpiTypespec, object);
  ASSERT_NE(outer, nullptr);
  vpiHandle dynamic = vpi_handle(vpiElemTypespec, outer);
  ASSERT_NE(dynamic, nullptr);
  vpiHandle associative = vpi_handle(vpiElemTypespec, dynamic);
  ASSERT_NE(associative, nullptr);
  EXPECT_EQ(vpi_get(vpiArrayType, associative), vpiAssocArray);
  EXPECT_EQ(vpi_handle(vpiIndexTypespec, associative), nullptr);
  vpiHandle element = vpi_handle(vpiElemTypespec, associative);
  ASSERT_NE(element, nullptr);
  EXPECT_EQ(vpi_get(vpiArrayType, element), vpiQueueArray);

  EXPECT_EQ(vpi_release_handle(element), 1);
  EXPECT_EQ(vpi_release_handle(associative), 1);
  EXPECT_EQ(vpi_release_handle(dynamic), 1);
  EXPECT_EQ(vpi_release_handle(outer), 1);
  EXPECT_EQ(vpi_release_handle(object), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, PrimaryNamedTypespecHasNoTypedefAlias) {
  Fixture fixture;
  fixture.database = makeNamedSemanticTypespecDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle named = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(named, nullptr);
  EXPECT_EQ(vpi_get(vpiType, named), vpiStructTypespec);
  EXPECT_EQ(vpi_get(vpiPacked, named), 1);
  EXPECT_EQ(vpi_handle(vpiTypedefAlias, named), nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFile, named), "test.sv");
  EXPECT_EQ(vpi_get(vpiLineNo, named), 7);
  EXPECT_EQ(vpi_get_str(vpiFullName, named), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  EXPECT_EQ(vpi_release_handle(named), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, BuiltinTypedefAliasReturnsOneUnnamedUnderlyingTypespec) {
  Fixture fixture;
  fixture.database = makeBuiltinAliasTypespecDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle named = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(named, nullptr);
  vpiHandle underlying = vpi_handle(vpiTypedefAlias, named);
  ASSERT_NE(underlying, nullptr);
  EXPECT_EQ(vpi_get(vpiType, underlying), vpiLogicTypespec);
  EXPECT_EQ(vpi_get_str(vpiName, underlying), nullptr);
  EXPECT_EQ(vpi_handle(vpiTypedefAlias, underlying), nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFile, underlying), "test.sv");
  EXPECT_EQ(vpi_get(vpiLineNo, underlying), 7);

  EXPECT_EQ(vpi_release_handle(underlying), 1);
  EXPECT_EQ(vpi_release_handle(named), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, DirectIntegralVectorTraversesOneLazyPackedDimension) {
  Fixture fixture;
  fixture.database = makeDirectIntegralVectorDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  auto integerValue = [](vpiHandle handle) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(handle, &value);
    return value.value.integer;
  };
  char name[] = "top.value";
  vpiHandle object = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(object, nullptr);
  vpiHandle vector = vpi_handle(vpiTypespec, object);
  ASSERT_NE(vector, nullptr);
  EXPECT_EQ(vpi_get(vpiType, vector), vpiLogicTypespec);
  EXPECT_EQ(vpi_get(vpiVector, vector), 1);
  vpiHandle left = vpi_handle(vpiLeftRange, vector);
  vpiHandle right = vpi_handle(vpiRightRange, vector);
  ASSERT_NE(left, nullptr);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(integerValue(left), -2);
  EXPECT_EQ(integerValue(right), 5);

  vpiHandle ranges = vpi_iterate(vpiRange, vector);
  ASSERT_NE(ranges, nullptr);
  vpiHandle range = vpi_scan(ranges);
  ASSERT_NE(range, nullptr);
  EXPECT_EQ(vpi_scan(ranges), nullptr);
  vpiHandle element = vpi_handle(vpiElemTypespec, vector);
  ASSERT_NE(element, nullptr);
  EXPECT_EQ(vpi_get(vpiType, element), vpiLogicTypespec);
  EXPECT_EQ(vpi_get(vpiVector, element), 0);
  EXPECT_EQ(vpi_iterate(vpiRange, element), nullptr);
  EXPECT_EQ(vpi_handle(vpiElemTypespec, element), nullptr);
  EXPECT_EQ(vpi_compare_objects(vector, element), 0);

  for (vpiHandle handle : {element, range, right, left, vector, object})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, NonArraySemanticPayloadIsNotAnElementTypespec) {
  Fixture fixture;
  fixture.database = makeMailboxSemanticDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char name[] = "top.value";
  vpiHandle object = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(object, nullptr);
  vpiHandle mailbox = vpi_handle(vpiTypespec, object);
  ASSERT_NE(mailbox, nullptr);
  EXPECT_EQ(vpi_get(vpiType, mailbox), vpiClassTypespec);
  EXPECT_EQ(vpi_get(vpiAutomatic, mailbox), 1);
  EXPECT_EQ(vpi_handle(vpiElemTypespec, mailbox), nullptr);

  EXPECT_EQ(vpi_release_handle(mailbox), 1);
  EXPECT_EQ(vpi_release_handle(object), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, RealAndShortRealUseRealValueFormatWithoutChangingBitStorage) {
  struct Case {
    VPIShapeType shape;
    uint32_t exactType;
    double first;
    double second;
  };
  for (const Case &testCase : {
           Case{VPIShapeType::ShortReal, vpiShortRealVar, 1.5, -2.25},
           Case{VPIShapeType::Real, vpiRealVar, 3.25, -7.5},
       }) {
    SCOPED_TRACE(testCase.exactType);
    Fixture fixture;
    fixture.database = makeVPIShapeDatabase(testCase.shape, testCase.exactType);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

    char valueName[] = "top.value";
    vpiHandle value = vpi_handle_by_name(valueName, nullptr);
    ASSERT_NE(value, nullptr);
    ASSERT_EQ(vpi_get(vpiType, value), testCase.exactType);

    s_vpi_value written{};
    written.format = vpiRealVal;
    written.value.real = testCase.first;
    EXPECT_EQ(vpi_put_value(value, &written, nullptr, vpiNoDelay), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);

    s_vpi_value read{};
    read.format = vpiObjTypeVal;
    vpi_get_value(value, &read);
    EXPECT_EQ(read.format, vpiRealVal);
    EXPECT_DOUBLE_EQ(read.value.real, testCase.first);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);

    written.value.real = testCase.second;
    EXPECT_EQ(vpi_put_value(value, &written, nullptr, vpiNoDelay), nullptr);
    read = {};
    read.format = vpiRealVal;
    vpi_get_value(value, &read);
    EXPECT_DOUBLE_EQ(read.value.real, testCase.second);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);

    EXPECT_EQ(vpi_release_handle(value), 1);
    talos_rt_v1_context_destroy(context);
  }

  // Cross-kind reads use the signed semantic/physical type and the complete
  // arbitrary-width conversion path rather than interpreting integer bits as
  // IEEE floating-point storage.
  Fixture fixture;
  fixture.database = makeVPIShapeDatabase(VPIShapeType::BasicVector, vpiIntVar);
  put32(fixture.database, 336 + 4,
        TALOS_RT_DESIGN_TYPE_SCALAR |
            ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_SIGNED |
              TALOS_RT_DESIGN_TYPE_PACKED)
             << 8));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char valueName[] = "top.value";
  vpiHandle value = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(value, nullptr);
  s_vpi_value real{};
  real.format = vpiRealVal;
  real.value.real = -1.0;
  vpi_get_value(value, &real);
  s_vpi_error_info error{};
  EXPECT_EQ(vpi_chk_error(&error), 0);
  EXPECT_DOUBLE_EQ(real.value.real, 0.0);
  // Cross-kind writes remain a separate mutation-path contract.
  real.value.real = -1.0;
  EXPECT_EQ(vpi_put_value(value, &real, nullptr, vpiNoDelay), nullptr);
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  EXPECT_STREQ(error.message,
               "vpiRealVal conversion is not implemented for non-real "
               "objects");
  EXPECT_EQ(vpi_release_handle(value), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReadsEveryScalarValueFormatAndResolvesObjectDefaults) {
  Fixture fixture;
  fixture.database = makeVPIShapeDatabase(VPIShapeType::BasicVector, vpiIntVar);
  put32(fixture.database, 336 + 4,
        TALOS_RT_DESIGN_TYPE_SCALAR |
            ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_SIGNED |
              TALOS_RT_DESIGN_TYPE_PACKED)
             << 8));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char valueName[] = "top.value";
  vpiHandle handle = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(handle, nullptr);
  s_vpi_value written{};
  written.format = vpiBinStrVal;
  char fourState[] = "10xz";
  written.value.str = fourState;
  EXPECT_EQ(vpi_put_value(handle, &written, nullptr, vpiNoDelay), nullptr);
  ASSERT_EQ(vpi_chk_error(nullptr), 0);

  s_vpi_value read{};
  read.format = vpiObjTypeVal;
  vpi_get_value(handle, &read);
  EXPECT_EQ(read.format, vpiIntVal);
  EXPECT_EQ(read.value.integer, 8);

  read = {};
  read.format = vpiBinStrVal;
  vpi_get_value(handle, &read);
  ASSERT_NE(read.value.str, nullptr);
  EXPECT_STREQ(read.value.str, "000010xz");

  read = {};
  read.format = vpiOctStrVal;
  vpi_get_value(handle, &read);
  ASSERT_NE(read.value.str, nullptr);
  EXPECT_STREQ(read.value.str, "01X");

  read = {};
  read.format = vpiHexStrVal;
  vpi_get_value(handle, &read);
  ASSERT_NE(read.value.str, nullptr);
  EXPECT_STREQ(read.value.str, "0X");

  read = {};
  read.format = vpiDecStrVal;
  vpi_get_value(handle, &read);
  ASSERT_NE(read.value.str, nullptr);
  EXPECT_STREQ(read.value.str, "x");

  read = {};
  read.format = vpiScalarVal;
  vpi_get_value(handle, &read);
  EXPECT_EQ(read.value.scalar, vpiZ);

  read = {};
  read.format = vpiIntVal;
  vpi_get_value(handle, &read);
  EXPECT_EQ(read.value.integer, 8);

  read = {};
  read.format = vpiRealVal;
  vpi_get_value(handle, &read);
  EXPECT_DOUBLE_EQ(read.value.real, 8.0);

  read = {};
  read.format = vpiStringVal;
  vpi_get_value(handle, &read);
  ASSERT_NE(read.value.str, nullptr);
  EXPECT_EQ(static_cast<unsigned char>(read.value.str[0]), 8);

  read = {};
  read.format = vpiVectorVal;
  vpi_get_value(handle, &read);
  ASSERT_NE(read.value.vector, nullptr);
  EXPECT_EQ(read.value.vector[0].aval, 10u);
  EXPECT_EQ(read.value.vector[0].bval, 3u);

  read = {};
  read.format = vpiStrengthVal;
  vpi_get_value(handle, &read);
  ASSERT_NE(read.value.strength, nullptr);
  EXPECT_EQ(read.value.strength[0].logic, vpiZ);
  EXPECT_EQ(read.value.strength[0].s0, vpiStrongDrive);
  EXPECT_EQ(read.value.strength[0].s1, vpiStrongDrive);
  EXPECT_EQ(read.value.strength[3].logic, vpi1);

  read = {};
  read.format = vpiTimeVal;
  vpi_get_value(handle, &read);
  ASSERT_NE(read.value.time, nullptr);
  EXPECT_EQ(read.value.time->type, vpiSimTime);
  EXPECT_EQ(read.value.time->high, 0u);
  EXPECT_EQ(read.value.time->low, 8u);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  char minusOne[] = "11111111";
  written.value.str = minusOne;
  EXPECT_EQ(vpi_put_value(handle, &written, nullptr, vpiNoDelay), nullptr);
  read = {};
  read.format = vpiDecStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "-1");
  read = {};
  read.format = vpiRealVal;
  vpi_get_value(handle, &read);
  EXPECT_DOUBLE_EQ(read.value.real, -1.0);
  read = {};
  read.format = vpiHexStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "ff");

  char allX[] = "xxxxxxxx";
  written.value.str = allX;
  EXPECT_EQ(vpi_put_value(handle, &written, nullptr, vpiNoDelay), nullptr);
  read = {};
  read.format = vpiHexStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "xx");
  read.format = vpiOctStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "xxx");

  char allZ[] = "zzzzzzzz";
  written.value.str = allZ;
  EXPECT_EQ(vpi_put_value(handle, &written, nullptr, vpiNoDelay), nullptr);
  read = {};
  read.format = vpiHexStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "zz");
  read.format = vpiOctStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "zzz");
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);

  Fixture packedString;
  packedString.database =
      makeVPIShapeDatabase(VPIShapeType::BasicVector, vpiReg);
  put64(packedString.database, 240 + 56, 32);
  put64(packedString.database, 240 + 64, 31);
  put64(packedString.database, 336 + 8, 32);
  put64(packedString.database, 336 + 16, 31);
  put64(packedString.database, 32, imageChecksum(packedString.database));
  packedString.execution.design_database = packedString.database.data();
  packedString.execution.design_database_size = packedString.database.size();
  context = nullptr;
  ASSERT_EQ(
      talos_rt_v1_context_create_for_design(&packedString.execution, &context),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  handle = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(handle, nullptr);
  char packedCharacters[] = "00000000010000010000000001000011";
  written.value.str = packedCharacters;
  EXPECT_EQ(vpi_put_value(handle, &written, nullptr, vpiNoDelay), nullptr);
  read = {};
  read.format = vpiStringVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, " A C");
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);

  struct DefaultCase {
    VPIShapeType shape;
    uint32_t type;
    PLI_INT32 format;
  };
  for (const DefaultCase &testCase : {
           DefaultCase{VPIShapeType::BasicScalar, vpiReg, vpiScalarVal},
           DefaultCase{VPIShapeType::BasicVector, vpiReg, vpiVectorVal},
           DefaultCase{VPIShapeType::BasicVector, vpiRegBit, vpiScalarVal},
           DefaultCase{VPIShapeType::PackedStructOneBit, vpiStructVar,
                       vpiVectorVal},
           DefaultCase{VPIShapeType::BasicVector, vpiTimeVar, vpiTimeVal},
       }) {
    SCOPED_TRACE(testCase.type);
    Fixture local;
    local.database = makeVPIShapeDatabase(testCase.shape, testCase.type);
    local.execution.design_database = local.database.data();
    local.execution.design_database_size = local.database.size();
    context = nullptr;
    ASSERT_EQ(talos_rt_v1_context_create_for_design(&local.execution, &context),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    handle = vpi_handle_by_name(valueName, nullptr);
    ASSERT_NE(handle, nullptr);
    read = {};
    read.format = vpiObjTypeVal;
    vpi_get_value(handle, &read);
    EXPECT_EQ(read.format, testCase.format);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(handle), 1);
    talos_rt_v1_context_destroy(context);
  }

  Fixture unsignedInteger;
  unsignedInteger.database =
      makeVPIShapeDatabase(VPIShapeType::BasicVector, vpiIntVar);
  unsignedInteger.execution.design_database = unsignedInteger.database.data();
  unsignedInteger.execution.design_database_size =
      unsignedInteger.database.size();
  context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&unsignedInteger.execution,
                                                  &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  handle = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(handle, nullptr);
  written.value.str = minusOne;
  EXPECT_EQ(vpi_put_value(handle, &written, nullptr, vpiNoDelay), nullptr);
  read = {};
  read.format = vpiDecStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "255");
  read = {};
  read.format = vpiRealVal;
  vpi_get_value(handle, &read);
  EXPECT_DOUBLE_EQ(read.value.real, 255.0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);

  // Decimal conversion is limb-based, so values wider than the host integer
  // types preserve their exact magnitude and two's-complement sign.
  Fixture wide;
  wide.database = makeDatabase();
  wide.execution.design_database = wide.database.data();
  wide.execution.design_database_size = wide.database.size();
  context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&wide.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  handle = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(handle, nullptr);
  std::string twoTo64 = "1" + std::string(64, '0');
  written.value.str = twoTo64.data();
  EXPECT_EQ(vpi_put_value(handle, &written, nullptr, vpiNoDelay), nullptr);
  read = {};
  read.format = vpiDecStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "18446744073709551616");
  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);

  wide.database = makeDatabase();
  constexpr uint64_t wideTypeOffset = 336;
  put32(wide.database, wideTypeOffset + 4,
        TALOS_RT_DESIGN_TYPE_SCALAR |
            ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_SIGNED |
              TALOS_RT_DESIGN_TYPE_PACKED)
             << 8));
  put64(wide.database, 32, imageChecksum(wide.database));
  wide.execution.design_database = wide.database.data();
  wide.execution.design_database_size = wide.database.size();
  context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&wide.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  handle = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(handle, nullptr);
  std::string minusOneWide(65, '1');
  written.value.str = minusOneWide.data();
  EXPECT_EQ(vpi_put_value(handle, &written, nullptr, vpiNoDelay), nullptr);
  read = {};
  read.format = vpiDecStrVal;
  vpi_get_value(handle, &read);
  EXPECT_STREQ(read.value.str, "-1");
  read = {};
  read.format = vpiRealVal;
  vpi_get_value(handle, &read);
  EXPECT_DOUBLE_EQ(read.value.real, -1.0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, NetStrengthReadsCanonicalStateOffsetWithoutChangingTiers) {
  constexpr uint64_t objectOffset = 240;
  Fixture fixture;
  fixture.bytecode = makeConnectedDriverBytecode();
  fixture.database = makeDatabase();
  put32(fixture.database, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_NET, vpiNet));
  // Source IDs and state coordinates are independent. A query that mistakes
  // this source identity for a stable state handle would inspect the wrong
  // connectivity component (or fail) instead of state bit 65.
  put64(fixture.database, objectOffset + 8, 999);
  put64(fixture.database, objectOffset + 80, 65);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.state_bit_count = 195;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  for (uint64_t bit = 130; bit != 195; ++bit) {
    const uint64_t mask = UINT64_C(1) << (bit % 64);
    context->stateValue[bit / 64] &= ~mask;
    context->stateUnknown[bit / 64] &= ~mask;
  }
  ASSERT_EQ(talos_rt_resolve_design_drivers(context, 130, 195), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char valueName[] = "top.value";
  vpiHandle net = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(net, nullptr);
  s_vpi_value read{};
  read.format = vpiStrengthVal;
  vpi_get_value(net, &read);
  ASSERT_NE(read.value.strength, nullptr);
  EXPECT_EQ(read.value.strength[0].logic, vpi0);
  EXPECT_EQ(read.value.strength[0].s0, vpiStrongDrive);
  EXPECT_EQ(read.value.strength[0].s1, vpiStrongDrive);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  vpiHandle selected = vpi_handle_by_index(net, 63);
  ASSERT_NE(selected, nullptr);
  read = {};
  read.format = vpiStrengthVal;
  vpi_get_value(selected, &read);
  ASSERT_NE(read.value.strength, nullptr);
  EXPECT_EQ(read.value.strength[0].logic, vpi0);
  EXPECT_EQ(read.value.strength[0].s0, vpiStrongDrive);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(selected), 1);
  EXPECT_EQ(vpi_release_handle(net), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ScalarNetReadsPreserveAmbiguousLowAndHighStrengths) {
  constexpr uint64_t objectOffset = 240;
  Fixture fixture;
  fixture.bytecode = makeStrengthDriverBytecode();
  fixture.database = makeDatabase();
  put32(fixture.database, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_NET, vpiNet));
  put64(fixture.database, objectOffset + 8, 999);
  put64(fixture.database, objectOffset + 80, 0);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.state_bit_count = 260;
  fixture.execution.checksum = imageChecksum(fixture.bytecode);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  auto setState = [&](uint64_t offset, bool value, bool unknown) {
    const uint64_t mask = UINT64_C(1) << (offset % 64);
    if (value)
      context->stateValue[offset / 64] |= mask;
    else
      context->stateValue[offset / 64] &= ~mask;
    if (unknown)
      context->stateUnknown[offset / 64] |= mask;
    else
      context->stateUnknown[offset / 64] &= ~mask;
  };
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char valueName[] = "top.value";
  vpiHandle net = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(net, nullptr);
  s_vpi_value read{};
  read.format = vpiScalarVal;

  setState(65, false, true);
  setState(130, true, true);
  setState(195, true, true);
  ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
  vpi_get_value(net, &read);
  EXPECT_EQ(read.value.scalar, vpiL);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  setState(65, true, true);
  setState(130, false, true);
  ASSERT_EQ(talos_rt_resolve_design_drivers(context, 65, 196), TALOS_RT_OK);
  vpi_get_value(net, &read);
  EXPECT_EQ(read.value.scalar, vpiH);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  EXPECT_EQ(vpi_release_handle(net), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, SemanticBackedValuesUseTheirBackingRepresentation) {
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t physicalTypeOffset = 336;
  constexpr uint64_t semanticTypesOffset = 496 + kSemanticDirectorySize;
  constexpr uint64_t semanticTypeOffset = semanticTypesOffset + 10 * 64;
  constexpr uint64_t semanticRootOffset =
      semanticTypesOffset + 11 * 64 + 10 * 24;
  struct Case {
    uint32_t objectType;
    uint32_t semanticKind;
    uint32_t publicTypespec;
    uint64_t width;
    PLI_INT32 defaultFormat;
  };
  for (const Case &testCase : {
           Case{vpiReg, TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL,
                vpiShortRealTypespec, 32, vpiRealVal},
           Case{vpiReg, TALOS_RT_DESIGN_SEMANTIC_REAL, vpiRealTypespec, 64,
                vpiRealVal},
           Case{vpiReg, TALOS_RT_DESIGN_SEMANTIC_STRING, vpiStringTypespec, 64,
                vpiStringVal},
       }) {
    SCOPED_TRACE(testCase.objectType);
    Fixture fixture;
    fixture.database = makeSemanticTraversalDatabase();
    put32(
        fixture.database, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STORAGE, testCase.objectType));
    put64(fixture.database, objectOffset + 56, testCase.width);
    put64(fixture.database, objectOffset + 64, testCase.width - 1);
    put64(fixture.database, objectOffset + 72, 0);
    put64(fixture.database, objectOffset + 80, 0);
    put32(fixture.database, physicalTypeOffset + 4,
          TALOS_RT_DESIGN_TYPE_SCALAR);
    put64(fixture.database, physicalTypeOffset + 8, testCase.width);
    put64(fixture.database, physicalTypeOffset + 16, testCase.width - 1);
    put64(fixture.database, physicalTypeOffset + 24, 0);
    put32(fixture.database, semanticTypeOffset,
          testCase.semanticKind |
              (testCase.publicTypespec
               << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
    put32(fixture.database, semanticTypeOffset + 4, 0);
    put32(fixture.database, semanticTypeOffset + 8, 0);
    put64(fixture.database, semanticTypeOffset + 48, 0);
    put32(fixture.database, semanticRootOffset + 4, 10);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.state_bit_count = testCase.width;
    fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                              TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                              TALOS_RT_EXECUTION_VPI_READ;

    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char valueName[] = "top.value";
    vpiHandle value = vpi_handle_by_name(valueName, nullptr);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(vpi_get(vpiType, value), testCase.objectType);
    s_vpi_value read{};
    read.format = testCase.defaultFormat;
    vpi_get_value(value, &read);
    if (testCase.defaultFormat == vpiRealVal)
      EXPECT_DOUBLE_EQ(read.value.real, 0.0);
    else {
      ASSERT_NE(read.value.str, nullptr);
      EXPECT_STREQ(read.value.str, "");
    }
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(value), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, GeneratedValuePoliciesRejectInvalidReadsBeforeStateAccess) {
  {
    Fixture fixture;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

    char valueName[] = "top.value";
    vpiHandle valueHandle = vpi_handle_by_name(valueName, nullptr);
    ASSERT_NE(valueHandle, nullptr);

    s_vpi_value value{};
    value.format = vpiSuppressVal;
    value.value.integer = 73;
    vpi_get_value(valueHandle, &value);
    EXPECT_EQ(value.format, vpiSuppressVal);
    EXPECT_EQ(value.value.integer, 73);
    s_vpi_error_info error{};
    EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
    EXPECT_STREQ(error.message,
                 "value format is not valid for this VPI object");

    vpi_get_value(valueHandle, nullptr);
    EXPECT_EQ(vpi_chk_error(&error), vpiError);
    EXPECT_STREQ(error.message, "VPI value destination is null");
    EXPECT_EQ(vpi_release_handle(valueHandle), 1);
    talos_rt_v1_context_destroy(context);
  }

  struct RejectedCase {
    VPIShapeType shape;
    uint32_t exactType;
    const char *message;
  };
  constexpr RejectedCase cases[] = {
      {VPIShapeType::UnpackedArrayOfScalar, vpiRegArray,
       "vpi_get_value is not defined for this VPI object"},
      // The compiler currently emits generic storage/net exact kinds. The
      // runtime must still reject the physical root shape before reading.
      {VPIShapeType::UnpackedArrayOfScalar, vpiReg,
       "vpi_get_value is not defined for a whole unpacked aggregate"},
      {VPIShapeType::UnpackedArrayOfVector, vpiNet,
       "vpi_get_value is not defined for a whole unpacked aggregate"},
      {VPIShapeType::UnpackedStruct, vpiStructVar,
       "vpi_get_value is not defined for a whole unpacked aggregate"},
      {VPIShapeType::UnpackedStruct, vpiReg,
       "vpi_get_value is not defined for a whole unpacked aggregate"},
      {VPIShapeType::UnpackedUnion, vpiNet,
       "vpi_get_value is not defined for a whole unpacked aggregate"},
  };
  for (const RejectedCase &testCase : cases) {
    SCOPED_TRACE(static_cast<unsigned>(testCase.shape));
    Fixture fixture;
    fixture.database = makeVPIShapeDatabase(testCase.shape, testCase.exactType);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char valueName[] = "top.value";
    vpiHandle valueHandle = vpi_handle_by_name(valueName, nullptr);
    ASSERT_NE(valueHandle, nullptr);
    s_vpi_value value{};
    value.format = vpiIntVal;
    value.value.integer = 91;
    vpi_get_value(valueHandle, &value);
    EXPECT_EQ(value.value.integer, 91);
    s_vpi_error_info error{};
    EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
    EXPECT_STREQ(error.message, testCase.message);
    EXPECT_EQ(vpi_release_handle(valueHandle), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, ClassDefinitionValueRestrictionTracksHandleProvenance) {
  constexpr uint64_t scopeOffset = 176;
  Fixture fixture;
  fixture.database = makeDatabase();
  put32(fixture.database, scopeOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiClassDefn));
  // Class member inventory is an explicit semantic relation. A physical
  // owner alone must not fabricate arbitrary VPI iterations.
  const uint64_t relationOffset = (fixture.database.size() + 7) & ~uint64_t{7};
  fixture.database.resize(relationOffset + 16, 0);
  put64(fixture.database, 24, fixture.database.size());
  put64(fixture.database, 160, relationOffset);
  put64(fixture.database, 168, 1);
  put32(fixture.database, relationOffset + 4, uint32_t{1} << 30);
  put16(fixture.database, relationOffset + 12, vpiVariables);
  put16(fixture.database, relationOffset + 14,
        designRelationSource(0, vpiClassDefn, true));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  // Physical ownership is not the restriction in 37.29 detail 2: a static
  // member reached independently by hierarchical name remains readable.
  char absoluteMemberName[] = "top.value";
  vpiHandle direct = vpi_handle_by_name(absoluteMemberName, nullptr);
  ASSERT_NE(direct, nullptr);
  EXPECT_EQ(vpi_get(vpiAutomatic, direct), 0);
  EXPECT_EQ(vpi_get(vpiHasActual, direct), 1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  vpiHandle directBit = vpi_handle_by_index(direct, 64);
  ASSERT_NE(directBit, nullptr);
  EXPECT_EQ(vpi_get(vpiAutomatic, directBit), 0);
  EXPECT_EQ(vpi_get(vpiHasActual, directBit), 1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  s_vpi_value directValue{};
  directValue.format = vpiIntVal;
  directValue.value.integer = 73;
  vpi_get_value(direct, &directValue);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(directValue.value.integer, 0);

  // The same object handle obtained relative to a class-definition handle is
  // provenance-restricted even though both paths resolve to one record.
  char className[] = "top";
  vpiHandle classDefinition = vpi_handle_by_name(className, nullptr);
  ASSERT_NE(classDefinition, nullptr);
  EXPECT_EQ(vpi_get(vpiType, classDefinition), vpiClassDefn);
  EXPECT_EQ(vpi_get(vpiAutomatic, classDefinition), 1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_get(vpiHasActual, classDefinition), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  vpiHandle lexicalVariables = vpi_iterate(vpiVariables, classDefinition);
  ASSERT_NE(lexicalVariables, nullptr);
  vpiHandle iteratedMember = vpi_scan(lexicalVariables);
  ASSERT_NE(iteratedMember, nullptr);
  EXPECT_EQ(vpi_get(vpiAutomatic, iteratedMember), 0);
  EXPECT_EQ(vpi_get(vpiHasActual, iteratedMember), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_scan(lexicalVariables), nullptr);
  char relativeMemberName[] = "value";
  vpiHandle derived = vpi_handle_by_name(relativeMemberName, classDefinition);
  ASSERT_NE(derived, nullptr);
  EXPECT_EQ(vpi_get(vpiAutomatic, derived), 0);
  EXPECT_EQ(vpi_get(vpiHasActual, derived), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  s_vpi_value derivedValue{};
  derivedValue.format = vpiIntVal;
  derivedValue.value.integer = 91;
  vpi_get_value(derived, &derivedValue);
  EXPECT_EQ(derivedValue.value.integer, 91);
  s_vpi_error_info error{};
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  EXPECT_STREQ(error.message,
               "vpi_get_value is not defined for a variable or event handle "
               "obtained from a class definition");

  vpiHandle derivedBit = vpi_handle_by_index(derived, 64);
  ASSERT_NE(derivedBit, nullptr);
  EXPECT_EQ(vpi_get(vpiAutomatic, derivedBit), 0);
  EXPECT_EQ(vpi_get(vpiHasActual, derivedBit), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  s_vpi_value derivedBitValue{};
  derivedBitValue.format = vpiIntVal;
  derivedBitValue.value.integer = 92;
  vpi_get_value(derivedBit, &derivedBitValue);
  EXPECT_EQ(derivedBitValue.value.integer, 92);
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  EXPECT_STREQ(error.message,
               "vpi_get_value is not defined for a variable or event handle "
               "obtained from a class definition");

  EXPECT_EQ(vpi_release_handle(derivedBit), 1);
  EXPECT_EQ(vpi_release_handle(derived), 1);
  EXPECT_EQ(vpi_release_handle(iteratedMember), 1);
  EXPECT_EQ(vpi_release_handle(classDefinition), 1);
  EXPECT_EQ(vpi_release_handle(directBit), 1);
  EXPECT_EQ(vpi_release_handle(direct), 1);
  talos_rt_v1_context_destroy(context);
}

void installStatementDatabase(Fixture &fixture) {
  fixture.database = makeStatementDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;
}

TEST(VPI, TraversesProcessAndStatementRelationsWithExactTypes) {
  Fixture fixture;
  installStatementDatabase(fixture);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char childName[] = "top.child";
  char processName[] = "top.child.proc";
  vpiHandle child = vpi_handle_by_name(childName, nullptr);
  vpiHandle process = vpi_handle_by_name(processName, nullptr);
  ASSERT_NE(child, nullptr);
  ASSERT_NE(process, nullptr);
  EXPECT_EQ(vpi_get(vpiType, process), vpiInitial);

  // Generic hierarchy iteration streams the immutable sibling chain, while
  // exact process kinds are recovered from the relation source metadata.
  vpiHandle processes = vpi_iterate(vpiProcess, child);
  ASSERT_NE(processes, nullptr);
  vpiHandle scannedProcess = vpi_scan(processes);
  ASSERT_NE(scannedProcess, nullptr);
  EXPECT_EQ(vpi_compare_objects(process, scannedProcess), 1);
  EXPECT_EQ(vpi_scan(processes), nullptr);
  // vpiInitial is a concrete vpiType, not an iteration selector. Static
  // processes are selected through the generated vpiProcess relation.
  EXPECT_EQ(vpi_iterate(vpiInitial, child), nullptr);

  vpiHandle body = vpi_handle(vpiStmt, process);
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(vpi_get(vpiType, body), vpiNamedBegin);
  EXPECT_EQ(vpi_get(vpiSize, body), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_STREQ(vpi_get_str(vpiName, body), "body");
  EXPECT_STREQ(vpi_get_str(vpiFullName, body), "top.child.body");
  EXPECT_STREQ(vpi_get_str(vpiFile, body), "test.sv");
  EXPECT_EQ(vpi_get(vpiLineNo, body), 8);
  vpiHandle statementScope = vpi_handle(vpiScope, body);
  ASSERT_NE(statementScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(child, statementScope), 1);

  // The image records the LRM mode. A process has a singular vpiStmt, while
  // a begin block exposes its ordered children only through iteration.
  EXPECT_EQ(vpi_iterate(vpiStmt, process), nullptr);
  EXPECT_EQ(vpi_handle(vpiStmt, body), nullptr);
  vpiHandle statements = vpi_iterate(vpiStmt, body);
  ASSERT_NE(statements, nullptr);
  vpiHandle first = vpi_scan(statements);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(vpi_get(vpiType, first), vpiFor);
  EXPECT_EQ(vpi_get(vpiLineNo, first), 9);
  EXPECT_EQ(vpi_get_str(vpiName, first), nullptr);
  EXPECT_EQ(vpi_get_str(vpiFullName, first), nullptr);
  vpiHandle nestedScope = vpi_handle(vpiScope, first);
  ASSERT_NE(nestedScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(body, nestedScope), 1);
  EXPECT_EQ(vpi_scan(statements), nullptr);

  vpiHandle second = vpi_handle(vpiStmt, first);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(vpi_get(vpiType, second), vpiNullStmt);
  EXPECT_EQ(vpi_get(vpiLineNo, second), 10);
  EXPECT_EQ(vpi_get_str(vpiName, second), nullptr);
  // A for statement is a scope only when its occurrence declares a loop
  // variable. This declaration-free loop is skipped in favor of its named
  // enclosing block.
  vpiHandle secondScope = vpi_handle(vpiScope, second);
  ASSERT_NE(secondScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(body, secondScope), 1);
  EXPECT_EQ(vpi_scan(statements), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  vpiHandle released = vpi_iterate(vpiStmt, body);
  ASSERT_NE(released, nullptr);
  EXPECT_EQ(vpi_release_handle(released), 1);
  EXPECT_EQ(vpi_scan(released), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  talos_rt_v1_context_destroy(context);
}

TEST(VPI, UsesIntrinsicKindsWithoutOutgoingRelations) {
  struct ProcessCase {
    uint32_t encodedKind;
    PLI_INT32 expectedKind;
    bool staticProcess;
  };
  for (ProcessCase processCase : {
           ProcessCase{vpiInitial, vpiInitial, true},
           ProcessCase{vpiFinal, vpiFinal, true},
           ProcessCase{vpiAlways, vpiAlways, true},
           ProcessCase{vpiTask, vpiTask, false},
           ProcessCase{0, vpiUndefined, false},
       }) {
    SCOPED_TRACE(processCase.expectedKind);
    Fixture fixture;
    fixture.database = makeCodeUnitDatabase();
    put32(fixture.database, 240,
          designRecordKind(TALOS_RT_DESIGN_RECORD_PROCESS,
                           processCase.encodedKind));
    put32(fixture.database, 244,
          processCase.encodedKind == 0
              ? static_cast<uint32_t>(TALOS_RT_DESIGN_CAP_INTERNAL)
              : 0);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                              TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                              TALOS_RT_EXECUTION_VPI_READ;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char rootName[] = "top";
    char processName[] = "top.proc";
    vpiHandle root = vpi_handle_by_name(rootName, nullptr);
    vpiHandle process = vpi_handle_by_name(processName, nullptr);
    ASSERT_NE(root, nullptr);
    if (processCase.expectedKind == vpiUndefined) {
      EXPECT_EQ(process, nullptr);
      talos_rt_v1_context_destroy(context);
      continue;
    }
    ASSERT_NE(process, nullptr);
    EXPECT_EQ(vpi_get(vpiType, process), processCase.expectedKind);
    vpiHandle processes = vpi_iterate(vpiProcess, root);
    if (processCase.staticProcess) {
      ASSERT_NE(processes, nullptr);
      EXPECT_EQ(vpi_compare_objects(process, vpi_scan(processes)), 1);
      EXPECT_EQ(vpi_scan(processes), nullptr);
    } else {
      EXPECT_EQ(processes, nullptr);
    }
    if (processCase.expectedKind == vpiTask) {
      vpiHandle taskFunctions = vpi_iterate(vpiTaskFunc, root);
      ASSERT_NE(taskFunctions, nullptr);
      EXPECT_EQ(vpi_compare_objects(process, vpi_scan(taskFunctions)), 1);
      EXPECT_EQ(vpi_get(vpiType, vpi_scan(taskFunctions)), vpiFunction);
      EXPECT_EQ(vpi_scan(taskFunctions), nullptr);
    }
    EXPECT_EQ(vpi_iterate(processCase.expectedKind, root), nullptr);
    talos_rt_v1_context_destroy(context);
  }

  for (uint32_t scopeKind :
       {uint32_t{vpiModule}, uint32_t{vpiInterface}, uint32_t{vpiProgram}}) {
    SCOPED_TRACE(scopeKind);
    Fixture fixture;
    fixture.database = makeCodeUnitDatabase();
    put32(fixture.database, 176,
          designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, scopeKind));
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                              TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                              TALOS_RT_EXECUTION_VPI_READ;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char rootName[] = "top";
    vpiHandle root = vpi_handle_by_name(rootName, nullptr);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(vpi_get(vpiType, root), scopeKind);
    // No statement relation is present; source dispatch still uses the
    // intrinsic interface/program/module kind.
    vpiHandle processes = vpi_iterate(vpiProcess, root);
    ASSERT_NE(processes, nullptr);
    EXPECT_EQ(vpi_get(vpiType, vpi_scan(processes)), vpiInitial);
    EXPECT_EQ(vpi_scan(processes), nullptr);
    talos_rt_v1_context_destroy(context);
  }

  Fixture fixture;
  installStatementDatabase(fixture);
  put32(fixture.database, 240,
        designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiInterface));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char rootName[] = "top";
  char childName[] = "top.child";
  vpiHandle root = vpi_handle_by_name(rootName, nullptr);
  vpiHandle child = vpi_handle_by_name(childName, nullptr);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(child, nullptr);
  EXPECT_EQ(vpi_get(vpiType, child), vpiInterface);
  EXPECT_EQ(vpi_iterate(vpiModule, root), nullptr);
  vpiHandle interfaces = vpi_iterate(vpiInterface, root);
  ASSERT_NE(interfaces, nullptr);
  EXPECT_EQ(vpi_compare_objects(child, vpi_scan(interfaces)), 1);
  EXPECT_EQ(vpi_scan(interfaces), nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReadsImmutableAlwaysTypeFromSparseImage) {
  struct AlwaysTypeCase {
    uint32_t value;
    const char *name;
  };
  for (const AlwaysTypeCase &testCase : {
           AlwaysTypeCase{vpiAlways, "vpiAlways"},
           AlwaysTypeCase{vpiAlwaysComb, "vpiAlwaysComb"},
           AlwaysTypeCase{vpiAlwaysFF, "vpiAlwaysFF"},
           AlwaysTypeCase{vpiAlwaysLatch, "vpiAlwaysLatch"},
       }) {
    SCOPED_TRACE(testCase.name);
    Fixture fixture;
    fixture.database = makeAlwaysTypeDatabase(testCase.value);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                              TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                              TALOS_RT_EXECUTION_VPI_READ;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

    char processName[] = "top.proc";
    char functionName[] = "top.fn";
    vpiHandle process = vpi_handle_by_name(processName, nullptr);
    vpiHandle function = vpi_handle_by_name(functionName, nullptr);
    ASSERT_NE(process, nullptr);
    ASSERT_NE(function, nullptr);
    EXPECT_EQ(vpi_get(vpiAlwaysType, process), testCase.value);
    EXPECT_EQ(vpi_get_str(vpiAlwaysType, process), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    EXPECT_EQ(vpi_get(vpiAlwaysType, function), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    EXPECT_EQ(vpi_get_str(vpiAlwaysType, function), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    EXPECT_FALSE(context->nativeScheduleDeoptimized);
    EXPECT_EQ(vpi_release_handle(function), 1);
    EXPECT_EQ(vpi_release_handle(process), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, ReadsImmutableCodeUnitAutomaticFromSparseImage) {
  for (const auto &[automaticTask, automaticFunction] :
       std::array<std::pair<bool, bool>, 3>{
           {{true, false}, {false, true}, {false, false}}}) {
    SCOPED_TRACE(testing::Message() << "task=" << automaticTask
                                    << " function=" << automaticFunction);
    Fixture fixture;
    fixture.database =
        makeAutomaticCodeUnitDatabase(automaticTask, automaticFunction);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                              TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                              TALOS_RT_EXECUTION_VPI_READ;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

    char taskName[] = "top.proc";
    char functionName[] = "top.fn";
    vpiHandle task = vpi_handle_by_name(taskName, nullptr);
    vpiHandle function = vpi_handle_by_name(functionName, nullptr);
    ASSERT_NE(task, nullptr);
    ASSERT_NE(function, nullptr);
    EXPECT_EQ(vpi_get(vpiType, task), vpiTask);
    EXPECT_EQ(vpi_get(vpiType, function), vpiFunction);
    EXPECT_EQ(vpi_get(vpiAutomatic, task), automaticTask);
    EXPECT_EQ(vpi_get(vpiAutomatic, function), automaticFunction);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_FALSE(context->nativeScheduleDeoptimized);
    EXPECT_EQ(vpi_release_handle(function), 1);
    EXPECT_EQ(vpi_release_handle(task), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, ProtectedAlwaysTypeIsDenied) {
  Fixture fixture;
  fixture.database = makeAlwaysTypeDatabase(vpiAlwaysFF, true);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  char processName[] = "top.proc";
  vpiHandle process = vpi_handle_by_name(processName, nullptr);
  ASSERT_NE(process, nullptr);
  EXPECT_EQ(vpi_get(vpiIsProtected, process), 1);
  EXPECT_EQ(vpi_get(vpiAlwaysType, process), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get_str(vpiAlwaysType, process), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_EQ(vpi_release_handle(process), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, RejectsAlwaysTypesOutsideGeneratedIntegerDomain) {
  Fixture fixture;
  fixture.database = makeAlwaysTypeDatabase(vpiAlwaysLatch + 1);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;
  talos_rt_context *context = nullptr;
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(context, nullptr);
}

TEST(VPI, BuildsStatementNamesFromCanonicalScopeOwners) {
  auto check = [](uint32_t processKind, uint32_t scopeKind,
                  const char *expectedFullName, bool expectProcessScope) {
    Fixture fixture;
    installStatementDatabase(fixture);
    constexpr size_t childScope = 240;
    constexpr size_t process = 304;
    constexpr size_t relations = 568;
    put32(fixture.database, childScope,
          designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, scopeKind));
    put32(fixture.database, process,
          designRecordKind(TALOS_RT_DESIGN_RECORD_PROCESS, processKind));
    put16(fixture.database, relations + 14,
          designRelationSource(1, static_cast<uint16_t>(processKind)));
    put64(fixture.database, 32, imageChecksum(fixture.database));

    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char processName[] = "top.child.proc";
    vpiHandle codeUnit = vpi_handle_by_name(processName, nullptr);
    ASSERT_NE(codeUnit, nullptr);
    vpiHandle body = vpi_handle(vpiStmt, codeUnit);
    ASSERT_NE(body, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, body), expectedFullName);
    vpiHandle scope = vpi_handle(vpiScope, body);
    ASSERT_NE(scope, nullptr);
    if (expectProcessScope) {
      EXPECT_EQ(vpi_compare_objects(codeUnit, scope), 1);
      EXPECT_EQ(vpi_get(vpiType, scope), static_cast<PLI_INT32>(processKind));
      EXPECT_STREQ(vpi_get_str(vpiName, scope), "proc");
      EXPECT_STREQ(vpi_get_str(vpiFullName, scope), "top.child.proc");
      vpiHandle ownerScope = vpi_handle(vpiScope, scope);
      ASSERT_NE(ownerScope, nullptr);
      EXPECT_EQ(vpi_get(vpiType, ownerScope),
                static_cast<PLI_INT32>(scopeKind));
    } else {
      EXPECT_EQ(vpi_get(vpiType, scope), static_cast<PLI_INT32>(scopeKind));
    }
    talos_rt_v1_context_destroy(context);
  };

  check(vpiTask, vpiModule, "top.child.proc.body", true);
  check(vpiInitial, vpiPackage, "top.child::body", false);
}

TEST(VPI, HonorsPerOccurrenceStatementScopes) {
  Fixture fixture;
  installStatementDatabase(fixture);
  put16(fixture.database, 400 + 36, vpiForeachStmt);
  put16(fixture.database, 400 + 38, TALOS_RT_DESIGN_STATEMENT_SCOPE);
  put32(fixture.database, 400 + 24, 0);
  put32(fixture.database, 520 + 8, 1);
  put16(fixture.database, 520 + 12, 1);
  put32(fixture.database, 520 + 16 + 8, 1);
  put16(fixture.database, 520 + 16 + 12, 2);
  put16(fixture.database, 568 + 16 + 14,
        designRelationSource(2, vpiForeachStmt));
  put64(fixture.database, 152, 2);
  put64(fixture.database, 32, imageChecksum(fixture.database));

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char processName[] = "top.child.proc";
  vpiHandle process = vpi_handle_by_name(processName, nullptr);
  ASSERT_NE(process, nullptr);
  vpiHandle body = vpi_handle(vpiStmt, process);
  ASSERT_NE(body, nullptr);
  vpiHandle loop = vpi_handle(vpiStmt, body);
  ASSERT_NE(loop, nullptr);
  vpiHandle nested = vpi_handle(vpiStmt, loop);
  ASSERT_NE(nested, nullptr);
  vpiHandle scope = vpi_handle(vpiScope, nested);
  ASSERT_NE(scope, nullptr);
  EXPECT_EQ(vpi_compare_objects(body, scope), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, RejectsScopeTraversalForStatementHelperKinds) {
  Fixture fixture;
  installStatementDatabase(fixture);
  constexpr size_t statements = 400;
  constexpr size_t sites = 520;
  constexpr size_t relations = 568;

  put16(fixture.database, statements + 40 + 36, vpiCase);
  put16(fixture.database, statements + 80 + 36, vpiCaseItem);
  put16(fixture.database, sites + 16 + 12, 0);
  put64(fixture.database, 152, 2);
  put16(fixture.database, relations + 32 + 12, vpiCaseItem);
  put16(fixture.database, relations + 32 + 14,
        designRelationSource(2, vpiCase, true));
  put64(fixture.database, 32, imageChecksum(fixture.database));

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char processName[] = "top.child.proc";
  vpiHandle process = vpi_handle_by_name(processName, nullptr);
  ASSERT_NE(process, nullptr);
  vpiHandle body = vpi_handle(vpiStmt, process);
  ASSERT_NE(body, nullptr);
  vpiHandle caseStatement = vpi_scan(vpi_iterate(vpiStmt, body));
  ASSERT_NE(caseStatement, nullptr);
  vpiHandle caseItem = vpi_scan(vpi_iterate(vpiCaseItem, caseStatement));
  ASSERT_NE(caseItem, nullptr);
  EXPECT_EQ(vpi_handle(vpiScope, caseItem), nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, PreservesDualHandleAndIterateStatementSemantics) {
  Fixture fixture;
  installStatementDatabase(fixture);
  constexpr size_t statements = 400;
  constexpr size_t sites = 520;
  constexpr size_t relations = 568;
  put16(fixture.database, statements + 36, vpiFor);
  put16(fixture.database, statements + 38, 0);
  put32(fixture.database, statements + 24, 0);
  put16(fixture.database, statements + 40 + 36, vpiNullStmt);
  put32(fixture.database, statements + 80 + 16, 0);
  put64(fixture.database, 152, 2);
  put32(fixture.database, sites + 8, 0);
  put16(fixture.database, sites + 12, 1);
  put32(fixture.database, sites + 16 + 8, 0);
  put16(fixture.database, sites + 16 + 12, 2);
  put16(fixture.database, relations + 16 + 12, vpiForInitStmt);
  put16(fixture.database, relations + 16 + 14, designRelationSource(2, vpiFor));
  put16(fixture.database, relations + 32 + 12, vpiForInitStmt);
  put16(fixture.database, relations + 32 + 14,
        designRelationSource(2, vpiFor, true));
  put32(fixture.database, relations + 32, 0);
  put32(fixture.database, relations + 32 + 4, (uint32_t{2} << 30) | 1);
  put32(fixture.database, relations + 32 + 8, 0);
  put64(fixture.database, 136, 2);
  put64(fixture.database, 32, imageChecksum(fixture.database));

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char processName[] = "top.child.proc";
  vpiHandle process = vpi_handle_by_name(processName, nullptr);
  ASSERT_NE(process, nullptr);
  vpiHandle loop = vpi_handle(vpiStmt, process);
  ASSERT_NE(loop, nullptr);
  EXPECT_EQ(vpi_get(vpiType, loop), vpiFor);

  vpiHandle singular = vpi_handle(vpiForInitStmt, loop);
  ASSERT_NE(singular, nullptr);
  vpiHandle iterator = vpi_iterate(vpiForInitStmt, loop);
  ASSERT_NE(iterator, nullptr);
  vpiHandle iteratorUse = vpi_handle(vpiUse, iterator);
  ASSERT_NE(iteratorUse, nullptr);
  EXPECT_EQ(vpi_compare_objects(iteratorUse, loop), 1);
  EXPECT_EQ(vpi_get(vpiType, iteratorUse), vpiFor);
  EXPECT_EQ(vpi_release_handle(iteratorUse), 1);
  vpiHandle first = vpi_scan(iterator);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(vpi_compare_objects(singular, first), 1);
  EXPECT_EQ(vpi_get(vpiType, first), vpiNullStmt);
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, TraversesScopeOwnedStatementRelations) {
  Fixture fixture;
  installStatementDatabase(fixture);
  constexpr size_t statements = 400;
  constexpr size_t relations = 568;
  for (size_t index = 0; index != 3; ++index) {
    size_t statement = statements + index * 40;
    put32(fixture.database, statement + 8, UINT32_MAX);
    put32(fixture.database, statement + 16, UINT32_MAX);
    put32(fixture.database, statement + 24, 0);
    put16(fixture.database, statement + 38, 0);
  }
  put16(fixture.database, statements + 36, vpiContAssign);
  put16(fixture.database, statements + 40 + 36, vpiContAssign);
  put16(fixture.database, statements + 80 + 36, vpiAliasStmt);
  put64(fixture.database, 152, 0);
  auto relation = [&](size_t index, uint32_t target, uint32_t ordinal,
                      uint16_t selector) {
    size_t offset = relations + index * 16;
    put32(fixture.database, offset, 1);
    put32(fixture.database, offset + 4, (uint32_t{2} << 30) | target);
    put32(fixture.database, offset + 8, ordinal);
    put16(fixture.database, offset + 12, selector);
    put16(fixture.database, offset + 14,
          designRelationSource(0, vpiModule, true));
  };
  relation(0, 0, 0, vpiContAssign);
  relation(1, 1, 1, vpiContAssign);
  relation(2, 2, 0, vpiAliasStmt);
  put64(fixture.database, 32, imageChecksum(fixture.database));

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char childName[] = "top.child";
  vpiHandle child = vpi_handle_by_name(childName, nullptr);
  ASSERT_NE(child, nullptr);
  EXPECT_EQ(vpi_handle(vpiContAssign, child), nullptr);
  vpiHandle assigns = vpi_iterate(vpiContAssign, child);
  ASSERT_NE(assigns, nullptr);
  EXPECT_EQ(vpi_get(vpiType, vpi_scan(assigns)), vpiContAssign);
  EXPECT_EQ(vpi_get(vpiType, vpi_scan(assigns)), vpiContAssign);
  EXPECT_EQ(vpi_scan(assigns), nullptr);
  vpiHandle aliases = vpi_iterate(vpiAliasStmt, child);
  ASSERT_NE(aliases, nullptr);
  EXPECT_EQ(vpi_get(vpiType, vpi_scan(aliases)), vpiAliasStmt);
  EXPECT_EQ(vpi_scan(aliases), nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, TraversesRelationsToScopeAndObjectRecords) {
  Fixture fixture;
  installStatementDatabase(fixture);
  constexpr size_t relations = 568;

  // IEEE 1800-2017 37.61: a process has a singular vpiModule relation.
  put64(fixture.database, 168, 1);
  put32(fixture.database, relations, 0);
  put32(fixture.database, relations + 4, 1); // Scope table, child module.
  put32(fixture.database, relations + 8, 0);
  put16(fixture.database, relations + 12, vpiModule);
  put16(fixture.database, relations + 14, designRelationSource(1, vpiInitial));
  put64(fixture.database, 32, imageChecksum(fixture.database));

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char processName[] = "top.child.proc";
  vpiHandle process = vpi_handle_by_name(processName, nullptr);
  ASSERT_NE(process, nullptr);
  vpiHandle module = vpi_handle(vpiModule, process);
  ASSERT_NE(module, nullptr);
  EXPECT_EQ(vpi_get(vpiType, module), vpiModule);
  EXPECT_STREQ(vpi_get_str(vpiFullName, module), "top.child");
  talos_rt_v1_context_destroy(context);

  // IEEE 1800-2017 37.5: a module iterates its static processes. Reuse the
  // same image storage with a target in the immutable object table.
  installStatementDatabase(fixture);
  put64(fixture.database, 168, 1);
  put32(fixture.database, relations, 1);
  put32(fixture.database, relations + 4, uint32_t{1} << 30);
  put32(fixture.database, relations + 8, 0);
  put16(fixture.database, relations + 12, vpiProcess);
  put16(fixture.database, relations + 14,
        designRelationSource(0, vpiModule, true));
  put64(fixture.database, 32, imageChecksum(fixture.database));

  context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char moduleName[] = "top.child";
  module = vpi_handle_by_name(moduleName, nullptr);
  ASSERT_NE(module, nullptr);
  vpiHandle processes = vpi_iterate(vpiProcess, module);
  ASSERT_NE(processes, nullptr);
  EXPECT_EQ(vpi_get(vpiIteratorType, processes), vpiProcess);
  process = vpi_scan(processes);
  ASSERT_NE(process, nullptr);
  EXPECT_EQ(vpi_get(vpiType, process), vpiInitial);
  EXPECT_STREQ(vpi_get_str(vpiFullName, process), "top.child.proc");
  EXPECT_EQ(vpi_scan(processes), nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, SeparatesHandleAndIterateModesForSameSelector) {
  Fixture fixture;
  fixture.database = makeNestedModuleRelationDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char moduleName[] = "top.child";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  ASSERT_NE(module, nullptr);

  // IEEE 1800-2017 37.5 assigns different meanings to these same-selector
  // modes: the singular edge names the containing module while iteration
  // enumerates child modules.
  vpiHandle containing = vpi_handle(vpiModule, module);
  ASSERT_NE(containing, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, containing), "top");
  vpiHandle elements = vpi_iterate(vpiModule, module);
  ASSERT_NE(elements, nullptr);
  vpiHandle firstElement = vpi_scan(elements);
  ASSERT_NE(firstElement, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, firstElement), "top.child.leaf");
  EXPECT_EQ(vpi_compare_objects(containing, firstElement), 0);
  EXPECT_EQ(vpi_scan(elements), nullptr);
  talos_rt_v1_context_destroy(context);

  // An entirely absent automatic parent group uses the same immutable
  // hierarchy fallback as an absent automatic child group.
  fixture.database = makeNestedModuleRelationDatabase();
  constexpr size_t relationOffset = 368;
  std::memcpy(fixture.database.data() + relationOffset,
              fixture.database.data() + relationOffset + 16, 16);
  put64(fixture.database, 168, 1);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  module = vpi_handle_by_name(moduleName, nullptr);
  ASSERT_NE(module, nullptr);
  containing = vpi_handle(vpiModule, module);
  ASSERT_NE(containing, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, containing), "top");
  elements = vpi_iterate(vpiModule, module);
  ASSERT_NE(elements, nullptr);
  firstElement = vpi_scan(elements);
  ASSERT_NE(firstElement, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, firstElement), "top.child.leaf");
  EXPECT_EQ(vpi_scan(elements), nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, RejectsAutomaticRelationsThatDisagreeWithOwnership) {
  Fixture fixture;
  installStatementDatabase(fixture);
  constexpr size_t relations = 568;

  // A module cannot claim itself as a direct child.
  put64(fixture.database, 168, 1);
  put32(fixture.database, relations, 1);
  put32(fixture.database, relations + 4, 1);
  put32(fixture.database, relations + 8, 0);
  put16(fixture.database, relations + 12, vpiModule);
  put16(fixture.database, relations + 14,
        designRelationSource(0, vpiModule, true));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  talos_rt_context *context = nullptr;
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);

  // A process must name its actual owning scope, not another same-kind scope.
  installStatementDatabase(fixture);
  put64(fixture.database, 168, 1);
  put32(fixture.database, relations, 0);
  put32(fixture.database, relations + 4, 0);
  put32(fixture.database, relations + 8, 0);
  put16(fixture.database, relations + 12, vpiModule);
  put16(fixture.database, relations + 14, designRelationSource(1, vpiInitial));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);

  // A statement must name its effective lexical scope. A same-kind physical
  // scope cannot replace the nearest scope-bearing parent statement.
  installStatementDatabase(fixture);
  put64(fixture.database, 136, 2);
  put64(fixture.database, 168, 3);
  put32(fixture.database, relations, 0);
  put32(fixture.database, relations + 4, (uint32_t{2} << 30) | 0);
  put32(fixture.database, relations + 8, 0);
  put16(fixture.database, relations + 12, vpiStmt);
  put16(fixture.database, relations + 14, designRelationSource(1, vpiInitial));
  put32(fixture.database, relations + 16, 0);
  put32(fixture.database, relations + 16 + 4, (uint32_t{2} << 30) | 1);
  put32(fixture.database, relations + 16 + 8, 0);
  put16(fixture.database, relations + 16 + 12, vpiStmt);
  put16(fixture.database, relations + 16 + 14,
        designRelationSource(2, vpiNamedBegin, true));
  put32(fixture.database, relations + 32, 1);
  put32(fixture.database, relations + 32 + 4, 1); // Wrong: physical child.
  put32(fixture.database, relations + 32 + 8, 0);
  put16(fixture.database, relations + 32 + 12, vpiScope);
  put16(fixture.database, relations + 32 + 14, designRelationSource(2, vpiFor));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);

  // The exact lexical target is accepted and returned by the relation-backed
  // query path.
  put32(fixture.database, relations + 32 + 4, (uint32_t{2} << 30) | 0);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char processName[] = "top.child.proc";
  vpiHandle process = vpi_handle_by_name(processName, nullptr);
  ASSERT_NE(process, nullptr);
  vpiHandle body = vpi_handle(vpiStmt, process);
  ASSERT_NE(body, nullptr);
  vpiHandle nested = vpi_scan(vpi_iterate(vpiStmt, body));
  ASSERT_NE(nested, nullptr);
  vpiHandle lexicalScope = vpi_handle(vpiScope, nested);
  ASSERT_NE(lexicalScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(body, lexicalScope), 1);
  talos_rt_v1_context_destroy(context);

  // Dense ordinals cannot duplicate a valid child and hide the remainder.
  installStatementDatabase(fixture);
  put64(fixture.database, 168, 2);
  for (size_t index = 0; index != 2; ++index) {
    size_t relation = relations + index * 16;
    put32(fixture.database, relation, 1);
    put32(fixture.database, relation + 4, uint32_t{1} << 30);
    put32(fixture.database, relation + 8, static_cast<uint32_t>(index));
    put16(fixture.database, relation + 12, vpiProcess);
    put16(fixture.database, relation + 14,
          designRelationSource(0, vpiModule, true));
  }
  put64(fixture.database, 32, imageChecksum(fixture.database));
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);
}

TEST(VPI, ConvertsValuesAndEnforcesMutationCapabilities) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char objectName[] = "top.value";
  vpiHandle object = vpi_handle_by_name(objectName, nullptr);
  ASSERT_NE(object, nullptr);

  s_vpi_value value{};
  value.format = vpiIntVal;
  value.value.integer = -1;
  EXPECT_EQ(vpi_put_value(object, &value, nullptr, vpiNoDelay), nullptr);
  value.value.integer = 0;
  vpi_get_value(object, &value);
  EXPECT_EQ(value.value.integer, -1);

  value = {};
  value.format = vpiVectorVal;
  vpi_get_value(object, &value);
  ASSERT_NE(value.value.vector, nullptr);
  EXPECT_EQ(value.value.vector[0].aval, UINT32_MAX);
  EXPECT_EQ(value.value.vector[0].bval, 0u);
  EXPECT_EQ(value.value.vector[2].aval, 1u);
  EXPECT_EQ(value.value.vector[2].bval, 0u);

  value = {};
  value.format = vpiScalarVal;
  value.value.scalar = vpiX;
  vpi_put_value(object, &value, nullptr, vpiNoDelay);
  value.value.scalar = vpi0;
  vpi_get_value(object, &value);
  EXPECT_EQ(value.value.scalar, vpiX);
  value = {};
  value.format = vpiIntVal;
  vpi_get_value(object, &value);
  EXPECT_EQ(value.value.integer, 0);

  char binary[] = "1_0xz?";
  value = {};
  value.format = vpiBinStrVal;
  value.value.str = binary;
  vpi_put_value(object, &value, nullptr, vpiForceFlag);
  value.value.str = nullptr;
  vpi_get_value(object, &value);
  ASSERT_NE(value.value.str, nullptr);
  const char *valueString = value.value.str;
  std::string formatted(value.value.str);
  ASSERT_GE(formatted.size(), 5u);
  EXPECT_EQ(formatted.substr(formatted.size() - 5), "10xzz");
  const char *propertyString = vpi_get_str(vpiFullName, object);
  ASSERT_NE(propertyString, nullptr);
  EXPECT_STREQ(propertyString, "top.value");
  EXPECT_STREQ(valueString, formatted.c_str());
  vpi_get_value(object, &value);
  EXPECT_STREQ(propertyString, "top.value");
  vpi_put_value(object, nullptr, nullptr, vpiReleaseFlag);

  char invalidBinary[] = "2";
  value.value.str = invalidBinary;
  vpi_put_value(object, &value, nullptr, vpiNoDelay);
  s_vpi_error_info error{};
  EXPECT_EQ(vpi_chk_error(&error), vpiError);
  EXPECT_STREQ(error.message, "invalid binary digit in VPI write");
  vpi_put_value(object, &value, nullptr, 2);
  EXPECT_EQ(vpi_chk_error(&error), vpiError);

  s_vpi_vlog_info info{};
  EXPECT_EQ(vpi_get_vlog_info(&info), 1);
  ASSERT_EQ(info.argc, 1);
  ASSERT_NE(info.argv, nullptr);
  EXPECT_STREQ(info.argv[0], "talos");
  EXPECT_STREQ(info.product, "talos");
  EXPECT_STREQ(info.version, TALOS_VERSION_STRING);
  EXPECT_EQ(vpi_get_vlog_info(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(object), 1);
  talos_rt_v1_context_destroy(context);

  Fixture readOnly;
  readOnly.database = makeDatabase(false);
  readOnly.execution.design_database = readOnly.database.data();
  readOnly.execution.design_database_size = readOnly.database.size();
  readOnly.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;
  ASSERT_EQ(
      talos_rt_v1_context_create_for_design(&readOnly.execution, &context),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  object = vpi_handle_by_name(objectName, nullptr);
  ASSERT_NE(object, nullptr);
  value = {};
  value.format = vpiIntVal;
  value.value.integer = 7;
  vpi_put_value(object, &value, nullptr, vpiNoDelay);
  EXPECT_EQ(vpi_chk_error(&error), vpiError);
  EXPECT_STREQ(error.message, "VPI mutation requires --vpi=full");
  EXPECT_EQ(vpi_release_handle(object), 1);
  talos_rt_v1_context_destroy(context);

  Fixture noSource;
  noSource.database = makeDatabase(true, false);
  noSource.execution.design_database = noSource.database.data();
  noSource.execution.design_database_size = noSource.database.size();
  ASSERT_EQ(
      talos_rt_v1_context_create_for_design(&noSource.execution, &context),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  object = vpi_handle_by_name(objectName, nullptr);
  ASSERT_NE(object, nullptr);
  EXPECT_EQ(vpi_get_str(vpiFile, object), nullptr);
  EXPECT_EQ(vpi_get(vpiLineNo, object), 0);
  EXPECT_EQ(vpi_release_handle(object), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ForceReleaseContinuouslyDrivenStorageRecordsCoveredPlanes) {
  Fixture fixture;
  // Narrow this fixture to the scalar <=64-bit reflection path. The general
  // conversion test above retains the original 65-bit object coverage.
  fixture.database = makeVPIShapeDatabase(VPIShapeType::BasicScalar, vpiReg);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 1),
            TALOS_RT_OK);

  // Two source-visible obligations alias the same canonical storage bit. This
  // test deliberately has no language waiter: coverage is a transition
  // consumer in its own right, even when scheduler fanout is otherwise empty.
  constexpr std::array<uint8_t, 1> zero{0};
  ASSERT_EQ(talos_rt_v1_coverage_finalize(context, 0, 2, zero.data(),
                                          zero.data(),
                                          TALOS_RT_COVERAGE_PERSIST_ALL),
            TALOS_RT_OK);
  uint64_t state = talos_rt_v1_native_state_static_handle(1);
  ASSERT_NE(state, UINT64_MAX);
  ASSERT_EQ(talos_rt_v1_coverage_toggle_bind(context, 0, 1, state),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_coverage_toggle_bind(context, 1, 1, state),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_coverage_toggle_seal(context), TALOS_RT_OK);

  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    size_t limbs = context->stateValue.size();
    context->continuousMask.assign(limbs, 0);
    context->continuousValue.assign(limbs, 0);
    context->continuousUnknown.assign(limbs, 0);
    context->continuousMask[0] = 1;
    // The retained continuous assignment currently drives X.
    context->continuousUnknown[0] = 1;
  }

  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char objectName[] = "top.value";
  vpiHandle object = vpi_handle_by_name(objectName, nullptr);
  ASSERT_NE(object, nullptr);

  s_vpi_value value{};
  value.format = vpiScalarVal;
  value.value.scalar = vpiZ;
  EXPECT_EQ(vpi_put_value(object, &value, nullptr, vpiForceFlag), nullptr);
  EXPECT_EQ(context->stateValue[0] & 1, 1u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 1u);
  EXPECT_EQ(vpi_put_value(object, nullptr, nullptr, vpiReleaseFlag), nullptr);
  EXPECT_EQ(context->stateValue[0] & 1, 0u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 1u);

  // Force X to Z, change the retained driver behind the force, then release
  // Z to one. These are diagnostic unknown-domain transitions only.
  EXPECT_EQ(vpi_put_value(object, &value, nullptr, vpiForceFlag), nullptr);
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->continuousValue[0] = 1;
    context->continuousUnknown[0] = 0;
  }
  EXPECT_EQ(vpi_put_value(object, nullptr, nullptr, vpiReleaseFlag), nullptr);
  EXPECT_EQ(context->stateValue[0] & 1, 1u);
  EXPECT_EQ(context->stateUnknown[0] & 1, 0u);

  // Complete the two denominator directions through the same force/release
  // route: one to zero on force and zero to one on release.
  value.value.scalar = vpi0;
  EXPECT_EQ(vpi_put_value(object, &value, nullptr, vpiForceFlag), nullptr);
  EXPECT_EQ(vpi_put_value(object, nullptr, nullptr, vpiReleaseFlag), nullptr);

  ASSERT_NE(context->coverage, nullptr);
  ASSERT_EQ(context->coverage->toggleCounters.size(), 8u);
  for (uint64_t alias = 0; alias != 2; ++alias) {
    uint64_t base = alias * 4;
    EXPECT_EQ(context->coverage->toggleCounters[base], 1u);
    EXPECT_EQ(context->coverage->toggleCounters[base + 1], 1u);
    EXPECT_EQ(context->coverage->toggleCounters[base + 2], 3u);
    EXPECT_EQ(context->coverage->toggleCounters[base + 3], 1u);
  }
  uint64_t covered = 0, total = 0;
  double percentage = 0;
  ASSERT_EQ(talos_rt_v1_coverage_query(context, TALOS_RT_COVERAGE_TOGGLE,
                                       &covered, &total, &percentage),
            TALOS_RT_OK);
  EXPECT_EQ(covered, 4u);
  EXPECT_EQ(total, 4u);
  EXPECT_DOUBLE_EQ(percentage, 100.0);

  EXPECT_EQ(vpi_release_handle(object), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReportsAnOwnedSnapshotOfInvocationArguments) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  std::array<std::string, 4> storage{"talos-sim", "+UVM_TESTNAME=smoke",
                                     "--seed=41", "design.cfg"};
  std::array<const char *, 4> arguments{};
  for (size_t index = 0; index != storage.size(); ++index)
    arguments[index] = storage[index].c_str();
  ASSERT_EQ(talos_rt_v1_context_configure_argv(
                context, static_cast<int>(arguments.size()), arguments.data()),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  s_vpi_vlog_info info{};
  ASSERT_EQ(vpi_get_vlog_info(&info), 1);
  ASSERT_EQ(info.argc, static_cast<PLI_INT32>(arguments.size()));
  ASSERT_NE(info.argv, nullptr);
  for (size_t index = 0; index != storage.size(); ++index)
    EXPECT_STREQ(info.argv[index], storage[index].c_str());
  EXPECT_STREQ(info.product, "talos");
  EXPECT_STREQ(info.version, TALOS_VERSION_STRING);

  for (std::string &argument : storage)
    argument.assign("changed");
  EXPECT_STREQ(info.argv[0], "talos-sim");
  EXPECT_STREQ(info.argv[1], "+UVM_TESTNAME=smoke");
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ExportsEveryReadQueryRoutineDeclaredByThePublicHeader) {
  EXPECT_NE(&vpi_chk_error, nullptr);
  EXPECT_NE(&vpi_compare_objects, nullptr);
  EXPECT_NE(&vpi_get, nullptr);
  EXPECT_NE(&vpi_get64, nullptr);
  EXPECT_NE(&vpi_get_cb_info, nullptr);
  EXPECT_NE(&vpi_get_data, nullptr);
  EXPECT_NE(&vpi_get_delays, nullptr);
  EXPECT_NE(&vpi_get_str, nullptr);
  EXPECT_NE(&vpi_get_systf_info, nullptr);
  EXPECT_NE(&vpi_get_time, nullptr);
  EXPECT_NE(&vpi_get_userdata, nullptr);
  EXPECT_NE(&vpi_get_value, nullptr);
  EXPECT_NE(&vpi_get_value_array, nullptr);
  EXPECT_NE(&vpi_get_vlog_info, nullptr);
  EXPECT_NE(&vpi_handle, nullptr);
  EXPECT_NE(&vpi_handle_by_index, nullptr);
  EXPECT_NE(&vpi_handle_by_multi_index, nullptr);
  EXPECT_NE(&vpi_handle_by_name, nullptr);
  EXPECT_NE(&vpi_handle_multi, nullptr);
  EXPECT_NE(&vpi_iterate, nullptr);
  EXPECT_NE(&vpi_mcd_name, nullptr);
  EXPECT_NE(&vpi_release_handle, nullptr);
  EXPECT_NE(&vpi_scan, nullptr);
  EXPECT_NE(&vpi_free_object, nullptr);
}

TEST(VPI, UnbackedReadQueryRoutinesReportDeterministicErrors) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char name[] = "top.value";
  vpiHandle object = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(object, nullptr);
  s_vpi_error_info error{};

  s_vpi_systf_data systf{};
  vpi_get_systf_info(object, &systf);
  EXPECT_EQ(vpi_chk_error(&error), vpiError);
  EXPECT_STREQ(error.message, "wrong-kind VPI handle");

  EXPECT_EQ(vpi_get_data(1, nullptr, 0), 0);
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  EXPECT_STREQ(error.message, "VPI save/restart data is unavailable");

  s_vpi_delay delay{};
  vpi_get_delays(object, &delay);
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  EXPECT_STREQ(error.message, "VPI delay metadata is unavailable");

  s_vpi_arrayvalue array{};
  array.value.rawvals = reinterpret_cast<PLI_BYTE8 *>(uintptr_t{1});
  vpi_get_value_array(object, &array, nullptr, 0);
  EXPECT_EQ(array.value.rawvals, nullptr);
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  EXPECT_STREQ(error.message,
               "VPI array query requires an unpacked array object");

  EXPECT_EQ(vpi_handle_multi(vpiInterModPath, object, object), nullptr);
  EXPECT_EQ(vpi_chk_error(&error), vpiError);
  EXPECT_STREQ(error.message,
               "VPI intermodule path requires port or port-bit handles");

  EXPECT_STREQ(vpi_mcd_name(1), "stdout");
  EXPECT_EQ(vpi_chk_error(&error), 0);
  EXPECT_EQ(vpi_release_handle(object), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, FileNameQueriesCoverMCDAndFDDescriptors) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  const std::filesystem::path base =
      std::filesystem::temp_directory_path() /
      ("talos-vpi-file-name-" +
       std::to_string(reinterpret_cast<uintptr_t>(context)));
  const std::string mcdPath = base.string() + ".mcd";
  const std::string fdPath = base.string() + ".fd";
  uint32_t mcd = 0;
  uint32_t fd = 0;
  ASSERT_EQ(
      talos_rt_v1_file_open_mcd(context, mcdPath.data(), mcdPath.size(), &mcd),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_file_open(context, fdPath.data(), fdPath.size(), "w+",
                                  2, &fd),
            TALOS_RT_OK);

  EXPECT_STREQ(vpi_mcd_name(mcd), mcdPath.c_str());
  EXPECT_STREQ(vpi_mcd_name(fd), fdPath.c_str());
  EXPECT_STREQ(vpi_mcd_name(UINT32_C(0x80000000)), "stdin");
  EXPECT_STREQ(vpi_mcd_name(UINT32_C(0x80000001)), "stdout");
  EXPECT_STREQ(vpi_mcd_name(UINT32_C(0x80000002)), "stderr");

  s_vpi_error_info error{};
  EXPECT_EQ(vpi_mcd_name(mcd | 1), nullptr);
  EXPECT_EQ(vpi_chk_error(&error), vpiError);
  EXPECT_STREQ(error.message,
               "invalid or non-single-channel VPI file descriptor");

  ASSERT_EQ(talos_rt_v1_file_close(context, mcd), TALOS_RT_OK);
  EXPECT_EQ(vpi_mcd_name(mcd), nullptr);
  EXPECT_EQ(vpi_chk_error(&error), vpiError);
  ASSERT_EQ(talos_rt_v1_file_close(context, fd), TALOS_RT_OK);
  EXPECT_EQ(vpi_mcd_name(fd), nullptr);
  EXPECT_EQ(vpi_chk_error(&error), vpiError);

  EXPECT_EQ(std::filesystem::remove(mcdPath), true);
  EXPECT_EQ(std::filesystem::remove(fdPath), true);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ValueResultStorageOutlivesHandlesAndIsSharedAcrossQueries) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char objectName[] = "top.value";
  vpiHandle first = vpi_handle_by_name(objectName, nullptr);
  vpiHandle second = vpi_handle_by_name(objectName, nullptr);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  ASSERT_NE(first, second);

  s_vpi_value firstValue{};
  firstValue.format = vpiVectorVal;
  vpi_get_value(first, &firstValue);
  ASSERT_NE(firstValue.value.vector, nullptr);
  std::array<s_vpi_vecval, 3> saved{};
  for (size_t index = 0; index != saved.size(); ++index)
    saved[index] = firstValue.value.vector[index];

  s_vpi_value secondValue{};
  secondValue.format = vpiVectorVal;
  vpi_get_value(second, &secondValue);
  ASSERT_NE(secondValue.value.vector, nullptr);
  // The two live handles must share the routine-family result storage.  A
  // per-handle buffer cannot satisfy this equality while both handles live.
  EXPECT_EQ(secondValue.value.vector, firstValue.value.vector);
  for (size_t index = 0; index != saved.size(); ++index) {
    EXPECT_EQ(secondValue.value.vector[index].aval, saved[index].aval);
    EXPECT_EQ(secondValue.value.vector[index].bval, saved[index].bval);
  }

  EXPECT_EQ(vpi_release_handle(first), 1);
  EXPECT_EQ(vpi_release_handle(second), 1);
  // Releasing every originating handle is not a vpi_get_value call and must
  // not invalidate the last result buffer.
  for (size_t index = 0; index != saved.size(); ++index) {
    EXPECT_EQ(secondValue.value.vector[index].aval, saved[index].aval);
    EXPECT_EQ(secondValue.value.vector[index].bval, saved[index].bval);
  }
  talos_rt_v1_context_destroy(context);
}

struct VPITimerProbe {
  std::vector<uint64_t> times;
  std::vector<double> scaledTimes;
  vpiHandle self = nullptr;
  vpiHandle peer = nullptr;
  bool rearm = false;
};

PLI_INT32 timerProbeCallback(p_cb_data data) {
  auto &probe = *reinterpret_cast<VPITimerProbe *>(data->user_data);
  EXPECT_EQ(data->reason, cbAfterDelay);
  EXPECT_NE(data->time, nullptr);
  EXPECT_EQ(data->value, nullptr);
  s_vpi_time now{};
  now.type = vpiSimTime;
  vpi_get_time(nullptr, &now);
  probe.times.push_back((uint64_t{now.high} << 32) | now.low);
  if (data->time->type == vpiSimTime) {
    EXPECT_EQ(data->time->high, now.high);
    EXPECT_EQ(data->time->low, now.low);
  } else {
    probe.scaledTimes.push_back(data->time->real);
  }
  if (probe.peer) {
    EXPECT_EQ(vpi_remove_cb(probe.peer), 1);
    probe.peer = nullptr;
  }
  if (probe.self) {
    EXPECT_EQ(vpi_remove_cb(probe.self), 1);
    probe.self = nullptr;
  }
  if (probe.rearm) {
    probe.rearm = false;
    s_vpi_time delay{};
    delay.type = vpiSimTime;
    s_cb_data callback{};
    callback.reason = cbAfterDelay;
    callback.cb_rtn = timerProbeCallback;
    callback.time = &delay;
    callback.user_data = data->user_data;
    probe.self = vpi_register_cb(&callback);
    EXPECT_NE(probe.self, nullptr);
  }
  return 17; // Callback return values do not terminate simulation.
}

TEST(VPI, TimersShareCalendarAndSupportCancellationAndRearming) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  VPITimerProbe early, late, canceled;
  auto add = [&](VPITimerProbe &probe, uint32_t delay) {
    s_vpi_time time{};
    time.type = vpiSimTime;
    time.low = delay;
    s_cb_data callback{};
    callback.reason = cbAfterDelay;
    callback.cb_rtn = timerProbeCallback;
    callback.time = &time;
    callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
    return vpi_register_cb(&callback);
  };
  // Deliberately register in a different order from deadline order.
  vpiHandle lateHandle = add(late, 29);
  ASSERT_NE(lateHandle, nullptr);
  early.self = add(early, 7);
  ASSERT_NE(early.self, nullptr);
  early.peer = add(canceled, 7);
  ASSERT_NE(early.peer, nullptr);
  early.rearm = true;
  s_cb_data copied{};
  vpi_get_cb_info(early.self, &copied);
  ASSERT_NE(copied.time, nullptr);
  EXPECT_EQ(copied.time->low, 7u);
  EXPECT_EQ(context->nextVPITimeCallback, 7u);
  EXPECT_FALSE(context->vpiObservationDemand);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  // Releasing the handle does not cancel a pending callback.
  EXPECT_EQ(vpi_release_handle(lateHandle), 1);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(early.times, std::vector<uint64_t>({7, 7}));
  EXPECT_EQ(late.times, std::vector<uint64_t>({29}));
  EXPECT_TRUE(canceled.times.empty());
  EXPECT_EQ(context->schedulerTime, 29u);
  EXPECT_FALSE(context->nextVPITimeCallback);
  EXPECT_FALSE(context->vpiTimeCallbackActive);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(late.times.size(), 1u);
  ASSERT_NE(add(canceled, 10), nullptr);
  talos_rt_v1_vpi_shutdown(context);
  EXPECT_FALSE(context->nextVPITimeCallback);
  talos_rt_v1_context_destroy(context);
}

namespace {
// A runtime-calendar plan in miniature: one generated owner whose ready bit is
// pending, an NBA it stages, and the NBA cut it asks the runtime to prepare.
struct EvalCutPlanState {
  std::array<talos_rt_process_instance_v1 *, 1> actors{};
  uint32_t ownerReady = 1;
  uint32_t ownerRuns = 0;
  bool staged = false;
  uint32_t commits = 0;
  uint32_t runs = 0;
  uint32_t timerRuns = 0;
};

talos_rt_status evalCutPlanBind(void *opaque, talos_rt_context *, uint32_t slot,
                                talos_rt_process_instance_v1 *instance) {
  auto *state = static_cast<EvalCutPlanState *>(opaque);
  if (!state || slot != 0)
    return TALOS_RT_INVALID_ARGUMENT;
  state->actors[0] = instance;
  return TALOS_RT_OK;
}

talos_rt_status evalCutPlanRun(void *opaque, talos_rt_context *context) {
  auto *state = static_cast<EvalCutPlanState *>(opaque);
  ++state->runs;
  if (state->ownerReady) {
    state->ownerReady = 0;
    ++state->ownerRuns;
    state->staged = true;
  }
  uint32_t region = UINT32_MAX;
  // The coordinator's NBA cut (IEEE 1800-2023 4.5): a due timed VPI callback
  // makes the runtime return the continuation to the plan entry.
  talos_rt_status status =
      talos_rt_v1_scheduler_prepare_eval_nba(context, &region);
  if (status != TALOS_RT_OK)
    return status;
  if (state->staged) {
    state->staged = false;
    ++state->commits;
  }
  return TALOS_RT_OK;
}

PLI_INT32 evalCutTimerCallback(p_cb_data data) {
  ++reinterpret_cast<EvalCutPlanState *>(data->user_data)->timerRuns;
  return 0;
}
} // namespace

// IEEE 1800-2023 4.4, 4.5, 9.4.2, 38.36.2: a timed callback due at an eval
// cut runs foreign code, so the cut returns its continuation to the plan
// entry (TALOS_RT_TIER_UNAVAILABLE). That is a handoff, not evidence against
// the generated schedule: the runtime runs the callback and re-enters the
// plan, which runs its pending owner once and commits its staged NBA once. A
// snapshot deoptimization would instead leave the generated owner's ready bit
// and staged NBA with no one to run them.
TEST(VPI, EvalCutTimedCallbackHandsOffWithoutDeoptimizing) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  EvalCutPlanState state;
  talos_rt_native_schedule_plan plan{};
  plan.size = sizeof(plan);
  plan.graph_layout_checksum = fixture.execution.checksum;
  plan.mutable_state = &state;
  plan.mutable_state_size = sizeof(state);
  plan.actor_capacity = 1;
  plan.bind = evalCutPlanBind;
  plan.run = evalCutPlanRun;
  plan.fallback_snapshot = planSnapshot;
  ASSERT_EQ(talos_rt_v1_scheduler_install_aot(context, &plan), TALOS_RT_OK);
  // The cut is only reachable from a runtime-calendar plan's generated code;
  // stand in for its flags after the structural validation.
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL |
                TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT;
  s_vpi_time delay{};
  delay.type = vpiSimTime;
  s_cb_data callback{};
  callback.reason = cbAfterDelay;
  callback.cb_rtn = evalCutTimerCallback;
  callback.time = &delay;
  callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&state);
  ASSERT_NE(vpi_register_cb(&callback), nullptr);

  ASSERT_EQ(talos_rt_v1_scheduler_run_aot(context), TALOS_RT_OK);
  EXPECT_EQ(state.timerRuns, 1u);
  EXPECT_EQ(state.ownerRuns, 1u);
  EXPECT_EQ(state.commits, 1u);
  EXPECT_EQ(state.runs, 2u);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_EQ(context->signalDiagnostics.aotFallbacks, 0u);
  EXPECT_EQ(context->nativeSchedulePlan, &plan);
  // The next entry runs the generated plan, not the runtime scheduler.
  ASSERT_EQ(talos_rt_v1_scheduler_run_aot(context), TALOS_RT_OK);
  EXPECT_EQ(state.runs, 3u);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  talos_rt_v1_context_destroy(context);
}

std::vector<std::pair<uint64_t, PLI_INT32>> syncProbeCalls;

PLI_INT32 syncProbeCallback(p_cb_data data) {
  EXPECT_NE(data->time, nullptr);
  s_vpi_time now{};
  now.type = vpiSimTime;
  vpi_get_time(nullptr, &now);
  syncProbeCalls.push_back(
      {(uint64_t{now.high} << 32) | now.low, data->reason});
  return 0;
}

TEST(VPI, SynchronizationCallbacksRunOnceInTheirRegion) {
  // IEEE 1800-2023 4.10 Table 4-1, 38.36.2: cbNBASynch runs before the NBA
  // region, cbReadWriteSynch after it (Post-NBA, 4.4.3.4) and cbReadOnlySynch
  // in Postponed of the time their delay selects, even when no other event is
  // scheduled then.
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  syncProbeCalls.clear();
  auto add = [&](PLI_INT32 reason, uint32_t delay) {
    s_vpi_time time{};
    time.type = vpiSimTime;
    time.low = delay;
    s_cb_data callback{};
    callback.reason = reason;
    callback.cb_rtn = syncProbeCallback;
    callback.time = &time;
    return vpi_register_cb(&callback);
  };
  ASSERT_NE(add(cbReadOnlySynch, 3), nullptr);
  ASSERT_NE(add(cbNBASynch, 3), nullptr);
  ASSERT_NE(add(cbReadWriteSynch, 0), nullptr);
  vpiHandle canceled = add(cbReadOnlySynch, 0);
  ASSERT_NE(canceled, nullptr);
  EXPECT_EQ(context->nextVPISyncCallback, 0u);
  EXPECT_TRUE(context->vpiObservationDemand);
  EXPECT_EQ(vpi_remove_cb(canceled), 1);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(syncProbeCalls,
            (std::vector<std::pair<uint64_t, PLI_INT32>>{
                {0, cbReadWriteSynch}, {3, cbNBASynch}, {3, cbReadOnlySynch}}));
  EXPECT_EQ(context->schedulerTime, 3u);
  EXPECT_FALSE(context->nextVPISyncCallback);
  EXPECT_FALSE(context->vpiObservationDemand);
  talos_rt_v1_vpi_shutdown(context);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, TimersValidateDelayAndCopyScaledObjectTime) {
  Fixture fixture;
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, "$root", 5, -12, -12, 0},
      {1, 0, "top", 3, -9, -12, 0},
  };
  fixture.execution.dpi_scopes = scopes;
  fixture.execution.dpi_scope_count = std::size(scopes);
  fixture.execution.dpi_time_precision = -12;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  VPITimerProbe probe;
  s_cb_data callback{};
  callback.reason = cbAfterDelay;
  callback.cb_rtn = timerProbeCallback;
  callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
  EXPECT_EQ(vpi_register_cb(&callback), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  s_vpi_time delay{};
  delay.type = vpiSuppressTime;
  callback.time = &delay;
  EXPECT_EQ(vpi_register_cb(&callback), nullptr);
  delay.type = vpiScaledRealTime;
  for (double invalid : {-1.0, std::numeric_limits<double>::infinity(),
                         std::numeric_limits<double>::quiet_NaN(), 1e30}) {
    delay.real = invalid;
    EXPECT_EQ(vpi_register_cb(&callback), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  }
  char top[] = "top";
  callback.obj = vpi_handle_by_name(top, nullptr);
  ASSERT_NE(callback.obj, nullptr);
  delay.real = 1.25; // ns -> 1250 global ps ticks.
  ASSERT_NE(vpi_register_cb(&callback), nullptr);
  EXPECT_EQ(context->nextVPITimeCallback, 1250u);
  // The time scale is captured independently of the registration and handle.
  EXPECT_EQ(vpi_release_handle(callback.obj), 1);
  callback = {};
  delay = {};
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(probe.times, std::vector<uint64_t>({1250}));
  EXPECT_EQ(probe.scaledTimes, std::vector<double>({1.25}));

  context->schedulerTime = UINT64_MAX - 1;
  delay.type = vpiSimTime;
  delay.low = 2;
  callback.reason = cbAfterDelay;
  callback.cb_rtn = timerProbeCallback;
  callback.time = &delay;
  callback.user_data = reinterpret_cast<PLI_BYTE8 *>(&probe);
  EXPECT_EQ(vpi_register_cb(&callback), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  delay.low = 1;
  ASSERT_NE(vpi_register_cb(&callback), nullptr);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(probe.times.back(), UINT64_MAX);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, QueriesSimulationAndObjectTimeWithoutSchedulerRegistration) {
  Fixture fixture;
  static constexpr char rootName[] = "$root";
  static constexpr char topName[] = "top";
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, rootName, sizeof(rootName) - 1, -12, -15, 0},
      {1, 0, topName, sizeof(topName) - 1, -9, -12, 0},
  };
  fixture.execution.dpi_scopes = scopes;
  fixture.execution.dpi_scope_count = std::size(scopes);
  fixture.execution.dpi_time_precision = -15;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  context->schedulerTime = UINT64_C(0x123456789abcdef0);

  EXPECT_EQ(vpi_get(vpiTimeUnit, nullptr), -12);
  EXPECT_EQ(vpi_get(vpiTimePrecision, nullptr), -12);

  char top[] = "top";
  char valueName[] = "top.value";
  vpiHandle module = vpi_handle_by_name(top, nullptr);
  vpiHandle value = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(module, nullptr);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(vpi_get(vpiTimeUnit, module), -9);
  EXPECT_EQ(vpi_get(vpiTimePrecision, module), -12);
  EXPECT_EQ(vpi_get(vpiTimeUnit, value), vpiUndefined);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  s_vpi_time time{};
  time.type = vpiSimTime;
  vpi_get_time(nullptr, &time);
  EXPECT_EQ(time.high, UINT32_C(0x12345678));
  EXPECT_EQ(time.low, UINT32_C(0x9abcdef0));
  EXPECT_EQ(time.real, 0.0);

  context->schedulerTime = 123456000;
  time = {};
  time.type = vpiScaledRealTime;
  vpi_get_time(module, &time);
  EXPECT_DOUBLE_EQ(time.real, 123.456);
  time = {};
  time.type = vpiScaledRealTime;
  vpi_get_time(value, &time);
  EXPECT_DOUBLE_EQ(time.real, 123.456);

  time.high = 1;
  time.low = 2;
  time.real = 3.0;
  time.type = vpiSuppressTime;
  vpi_get_time(nullptr, &time);
  EXPECT_EQ(time.high, 0u);
  EXPECT_EQ(time.low, 0u);
  EXPECT_EQ(time.real, 0.0);

  time.type = 99;
  vpi_get_time(nullptr, &time);
  s_vpi_error_info error{};
  EXPECT_EQ(vpi_chk_error(&error), vpiError);
  EXPECT_STREQ(error.message, "unsupported VPI time format");
  vpi_get_time(nullptr, nullptr);
  EXPECT_EQ(vpi_chk_error(&error), vpiError);
  EXPECT_STREQ(error.message, "VPI time destination is null");

  EXPECT_FALSE(context->nativeScheduleDeoptimized);
  EXPECT_EQ(vpi_release_handle(value), 1);
  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, IteratesCanonicalSchedulerTimeQueuesOnDemand) {
  Fixture fixture;
  static constexpr char rootName[] = "$root";
  static constexpr char topName[] = "top";
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, rootName, sizeof(rootName) - 1, -12, -12, 0},
      {1, 0, topName, sizeof(topName) - 1, -9, -12, 0},
  };
  fixture.execution.dpi_scopes = scopes;
  fixture.execution.dpi_scope_count = std::size(scopes);
  fixture.execution.dpi_time_precision = -12;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  context->schedulerTime = 10;

  ScheduledProcess process;
  process.instance = reinterpret_cast<talos_rt_process_instance_v1 *>(1);
  process.started = true;
  process.suspendKind = TALOS_RT_SUSPEND_DELAY;
  process.wakeTime = 40;
  context->scheduledProcesses.push_back(std::move(process));
  ScheduledProcess finalProcess;
  finalProcess.instance = reinterpret_cast<talos_rt_process_instance_v1 *>(1);
  finalProcess.phase = 1;
  finalProcess.started = true;
  finalProcess.suspendKind = TALOS_RT_SUSPEND_DELAY;
  finalProcess.wakeTime = 11;
  context->scheduledProcesses.push_back(std::move(finalProcess));

  ScheduledDesignTask task;
  task.started = true;
  task.suspendKind = TALOS_RT_SUSPEND_DELAY;
  task.wakeTime = 30;
  context->scheduledDesignTasks.push_back(std::move(task));
  ScheduledDesignTask terminatedTask;
  terminatedTask.started = true;
  terminatedTask.terminated = true;
  terminatedTask.suspendKind = TALOS_RT_SUSPEND_DELAY;
  terminatedTask.wakeTime = 12;
  context->scheduledDesignTasks.push_back(std::move(terminatedTask));

  ScheduledNBA nba;
  nba.dueTime = 20;
  context->enqueueNBA(ScheduledNBA(nba));
  ScheduledNBA cancelledNBA;
  cancelledNBA.dueTime = 21;
  cancelledNBA.cancelled = true;
  context->enqueueNBA(ScheduledNBA(cancelledNBA));
  ScheduledNBA inertial;
  inertial.dueTime = 70;
  context->scheduledInertialPathNBAs.emplace(std::pair{70u, 1u}, inertial);
  ScheduledManagedNBA managed;
  managed.dueTime = 60;
  context->scheduledManagedNBAs.push_back(std::move(managed));
  ScheduledDesignNBA designNBA;
  designNBA.sequence = 1; // Nonzero identifies a live queued update.
  designNBA.dueTime = 50;
  context->scheduledDesignNBAs.push_back(std::move(designNBA));
  context->scheduledDesignEvents.push_back({1, 80});
  context->clockOccurrences = std::make_unique<ClockOccurrenceFeatureState>();
  context->clockOccurrences->replaceableEvents =
      std::make_unique<ReplaceableEventFeatureState>();
  context->clockOccurrences->replaceableEvents->calendar.emplace(
      std::pair{90u, 2u}, ScheduledDesignEvent{2, 90});
  context->scheduledPassSwitchEvents.emplace(std::pair{UINT64_MAX, 3u},
                                             ScheduledPassSwitchEvent{});
  // This lazy heap entry is deliberately stale and must never be exposed.
  context->scheduledProcessDelayHeap.emplace_back(13, 999);

  vpiHandle iterator = vpi_iterate(vpiTimeQueue, nullptr);
  ASSERT_NE(iterator, nullptr);
  EXPECT_EQ(vpi_get(vpiIteratorType, iterator), vpiTimeQueue);
  EXPECT_EQ(vpi_handle(vpiUse, iterator), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  // Iterator contents are a snapshot, not a live view of scheduler storage.
  context->scheduledNBAs.front().dueTime = 25;

  const std::array<uint64_t, 9> expected{20, 30, 40, 50,        60,
                                         70, 80, 90, UINT64_MAX};
  for (uint64_t scheduledTime : expected) {
    vpiHandle queue = vpi_scan(iterator);
    ASSERT_NE(queue, nullptr);
    EXPECT_EQ(vpi_get(vpiAllocScheme, queue), vpiOtherScheme);
    EXPECT_EQ(vpi_get(vpiType, queue), vpiTimeQueue);
    EXPECT_STREQ(vpi_get_str(vpiType, queue), "vpiTimeQueue");
    EXPECT_EQ(vpi_get(vpiIsProtected, queue), 0);
    s_vpi_time time{};
    time.type = vpiSimTime;
    vpi_get_time(queue, &time);
    EXPECT_EQ((uint64_t{time.high} << 32) | time.low, scheduledTime);
    time = {};
    time.type = vpiScaledRealTime;
    vpi_get_time(queue, &time);
    EXPECT_EQ(time.real, static_cast<double>(scheduledTime));
    EXPECT_EQ(vpi_release_handle(queue), 1);
  }
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_FALSE(context->nativeScheduleDeoptimized);

  context->scheduledProcesses.clear();
  context->scheduledDesignTasks.clear();
  context->scheduledNBAs.clear();
  context->scheduledInertialPathNBAs.clear();
  context->scheduledManagedNBAs.clear();
  context->scheduledDesignNBAs.clear();
  context->scheduledDesignEvents.clear();
  context->scheduledPassSwitchEvents.clear();
  context->scheduledProcessDelayHeap.clear();
  context->clockOccurrences.reset();
  EXPECT_EQ(vpi_iterate(vpiTimeQueue, nullptr), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  // A running event is itself before read-only synchronization and therefore
  // keeps the current numeric time queue visible. Once that event boundary is
  // cleared, the same empty scheduler is at/after read-only synchronization.
  context->activeExecRegion = TALOS_RT_REGION_ACTIVE;
  iterator = vpi_iterate(vpiTimeQueue, nullptr);
  ASSERT_NE(iterator, nullptr);
  vpiHandle current = vpi_scan(iterator);
  ASSERT_NE(current, nullptr);
  s_vpi_time currentTime{};
  currentTime.type = vpiSimTime;
  vpi_get_time(current, &currentTime);
  EXPECT_EQ(currentTime.high, 0u);
  EXPECT_EQ(currentTime.low, 10u);
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  EXPECT_EQ(vpi_release_handle(current), 1);
  context->activeExecRegion = TALOS_RT_REGION_POSTPONED;
  EXPECT_EQ(vpi_iterate(vpiTimeQueue, nullptr), nullptr);

  context->activeExecRegion = UINT32_MAX;
  ScheduledProcess postponed;
  postponed.instance = reinterpret_cast<talos_rt_process_instance_v1 *>(1);
  postponed.queuedRegion = TALOS_RT_REGION_POSTPONED;
  context->scheduledProcesses.push_back(std::move(postponed));
  ScheduledNBA postponedNBA;
  postponedNBA.dueTime = context->schedulerTime;
  postponedNBA.execRegion = TALOS_RT_REGION_POSTPONED;
  context->enqueueNBA(std::move(postponedNBA));
  EXPECT_EQ(vpi_iterate(vpiTimeQueue, nullptr), nullptr);
  context->scheduledProcesses.front().queuedRegion = TALOS_RT_REGION_ACTIVE;
  iterator = vpi_iterate(vpiTimeQueue, nullptr);
  ASSERT_NE(iterator, nullptr);
  current = vpi_scan(iterator);
  ASSERT_NE(current, nullptr);
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  EXPECT_EQ(vpi_release_handle(current), 1);
  context->scheduledProcesses.clear();
  context->scheduledNBAs.clear();

  talos_rt_v1_context_destroy(context);
}

TEST(VPI, CurrentTimeQueueInspectionIsExactAndSideEffectFree) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  context->schedulerTime = 10;
  context->activeExecRegion = UINT32_MAX;
  context->signalDiagnosticsEnabled = true;

  auto currentQueueVisible = [&]() {
    vpiHandle iterator = vpi_iterate(vpiTimeQueue, nullptr);
    if (!iterator)
      return false;
    vpiHandle queue = vpi_scan(iterator);
    EXPECT_EQ(vpi_release_handle(iterator), 1);
    if (queue) {
      EXPECT_EQ(vpi_release_handle(queue), 1);
    }
    return queue != nullptr;
  };
  auto installDesignTask = [&](ScheduledDesignTask task) {
    size_t index = context->scheduledDesignTasks.size();
    context->scheduledDesignTaskIndices.emplace(task.id, index);
    context->designPollCandidates.insert(task.id);
    context->scheduledDesignTasks.push_back(std::move(task));
  };
  auto clearDesignTasks = [&]() {
    context->scheduledDesignTasks.clear();
    context->scheduledDesignTaskIndices.clear();
    context->designPollCandidates.clear();
  };

  struct WaitRecord {
    talos_rt_wait_record_v1 wait;
    talos_rt_wait_entry_v1 entry;
  };

  // Event-generation readiness is shared with the bytecode scheduler rather
  // than approximated by the VPI query.
  WaitRecord eventRecord{{TALOS_RT_VERSION, TALOS_RT_SUSPEND_EVENT, 0, 1, 0, 0},
                         {77, TALOS_RT_WAIT_EDGE_NONE, 0}};
  ScheduledDesignTask eventTask;
  eventTask.id = 101;
  eventTask.started = true;
  eventTask.suspendKind = TALOS_RT_SUSPEND_EVENT;
  eventTask.queuedRegion = TALOS_RT_REGION_ACTIVE;
  eventTask.waitSize = sizeof(eventRecord);
  eventTask.scratchOffset = sizeof(eventRecord);
  eventTask.frame.resize(sizeof(eventRecord));
  std::memcpy(eventTask.frame.data(), &eventRecord, sizeof(eventRecord));
  eventTask.waitGenerations.push_back(0);
  context->events[77].generation = 1;
  installDesignTask(std::move(eventTask));
  EXPECT_TRUE(currentQueueVisible());
  clearDesignTasks();

  // A slot-final timing coordinator sorts immediately before true Postponed
  // work and therefore still precedes the read-only synchronization point.
  WaitRecord slotFinalRecord{{TALOS_RT_VERSION, TALOS_RT_SUSPEND_EDGE,
                              TALOS_RT_WAIT_CLOCK_OCCURRENCE |
                                  TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL,
                              1, 0, 0},
                             {91, TALOS_RT_WAIT_EDGE_POSEDGE, 1}};
  ScheduledDesignTask slotFinalTask;
  slotFinalTask.id = 102;
  slotFinalTask.started = true;
  slotFinalTask.suspendKind = TALOS_RT_SUSPEND_EDGE;
  slotFinalTask.signalTriggered = true;
  slotFinalTask.queuedRegion = TALOS_RT_REGION_OBSERVED;
  slotFinalTask.waitSize = sizeof(slotFinalRecord);
  slotFinalTask.scratchOffset = sizeof(slotFinalRecord);
  slotFinalTask.frame.resize(sizeof(slotFinalRecord));
  std::memcpy(slotFinalTask.frame.data(), &slotFinalRecord,
              sizeof(slotFinalRecord));
  installDesignTask(std::move(slotFinalTask));
  EXPECT_TRUE(currentQueueVisible());
  clearDesignTasks();

  // Urgent scheduler work is promoted to region zero even when its stored
  // queue region is Postponed.
  ScheduledDesignTask urgentTask;
  urgentTask.id = 103;
  urgentTask.urgent = true;
  urgentTask.queuedRegion = TALOS_RT_REGION_POSTPONED;
  installDesignTask(std::move(urgentTask));
  EXPECT_TRUE(currentQueueVisible());
  clearDesignTasks();

  // Invalid managed waits are not runnable, but inspecting them must not
  // poison scheduler status or diagnostics.
  WaitRecord invalidMailbox{{TALOS_RT_VERSION, TALOS_RT_SUSPEND_MAILBOX,
                             TALOS_RT_WAIT_MAILBOX_NOT_EMPTY, 1, 0, 0},
                            {0, TALOS_RT_WAIT_EDGE_NONE, 0}};
  ScheduledDesignTask mailboxTask;
  mailboxTask.id = 104;
  mailboxTask.started = true;
  mailboxTask.suspendKind = TALOS_RT_SUSPEND_MAILBOX;
  mailboxTask.queuedRegion = TALOS_RT_REGION_ACTIVE;
  mailboxTask.waitSize = sizeof(invalidMailbox);
  mailboxTask.scratchOffset = sizeof(invalidMailbox);
  mailboxTask.frame.resize(sizeof(invalidMailbox));
  std::memcpy(mailboxTask.frame.data(), &invalidMailbox,
              sizeof(invalidMailbox));
  installDesignTask(std::move(mailboxTask));
  const uint64_t readinessCalls = context->signalDiagnostics.readinessCalls;
  const talos_rt_status schedulerStatus = context->schedulerStatus;
  EXPECT_FALSE(currentQueueVisible());
  EXPECT_EQ(context->signalDiagnostics.readinessCalls, readinessCalls);
  EXPECT_EQ(context->schedulerStatus, schedulerStatus);
  clearDesignTasks();

  // Native readiness inspection has the same side-effect-free contract.
  talos_rt_frame_field_v1 waitField{TALOS_RT_FRAME_WAIT,
                                    TALOS_RT_FRAME_FIELD_FLAGS_NONE,
                                    0,
                                    sizeof(invalidMailbox),
                                    alignof(WaitRecord),
                                    0};
  talos_rt_frame_layout_v1 frameLayout{TALOS_RT_VERSION,
                                       0,
                                       sizeof(invalidMailbox),
                                       alignof(WaitRecord),
                                       &waitField,
                                       1,
                                       0,
                                       nullptr,
                                       0};
  talos_rt_process_descriptor_v1 descriptor{};
  descriptor.frame_layout = &frameLayout;
  talos_rt_process_instance_v1 instance{};
  instance.descriptor = &descriptor;
  instance.frame = &invalidMailbox;
  instance.frame_size = sizeof(invalidMailbox);
  ScheduledProcess nativeMailbox;
  nativeMailbox.instance = &instance;
  nativeMailbox.started = true;
  nativeMailbox.suspendKind = TALOS_RT_SUSPEND_MAILBOX;
  nativeMailbox.queuedRegion = TALOS_RT_REGION_ACTIVE;
  nativeMailbox.waitSize = sizeof(invalidMailbox);
  context->scheduledProcesses.push_back(std::move(nativeMailbox));
  EXPECT_FALSE(currentQueueVisible());
  EXPECT_EQ(context->signalDiagnostics.readinessCalls, readinessCalls);
  EXPECT_EQ(context->schedulerStatus, schedulerStatus);
  context->scheduledProcesses.clear();

  // Cold inspection must not compact the scheduler's lazy unstarted set.
  context->unstartedActiveActors.insert(999);
  EXPECT_FALSE(currentQueueVisible());
  EXPECT_EQ(context->unstartedActiveActors.count(999), 1u);
  context->unstartedActiveActors.clear();

  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ResolvesTimescalesByExactReflectionScopeIdentity) {
  Fixture fixture;
  installStatementDatabase(fixture);
  static constexpr char rootName[] = "$root";
  static constexpr char topName[] = "top";
  static constexpr char childName[] = "top.child";
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, rootName, sizeof(rootName) - 1, -12, -12, 0},
      {1, 0, topName, sizeof(topName) - 1, -9, -12, 0},
      {2, 1, childName, sizeof(childName) - 1, -6, -12, 0},
  };
  fixture.execution.dpi_scopes = scopes;
  fixture.execution.dpi_scope_count = std::size(scopes);
  fixture.execution.dpi_time_precision = -12;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  context->schedulerTime = 1000;

  char topPath[] = "top";
  char childPath[] = "top.child";
  char processPath[] = "top.child.proc";
  vpiHandle top = vpi_handle_by_name(topPath, nullptr);
  vpiHandle child = vpi_handle_by_name(childPath, nullptr);
  vpiHandle process = vpi_handle_by_name(processPath, nullptr);
  ASSERT_NE(top, nullptr);
  ASSERT_NE(child, nullptr);
  ASSERT_NE(process, nullptr);
  EXPECT_EQ(vpi_get(vpiTimeUnit, top), -9);
  EXPECT_EQ(vpi_get(vpiTimePrecision, top), -12);
  EXPECT_EQ(vpi_get(vpiTimeUnit, child), -6);
  EXPECT_EQ(vpi_get(vpiTimePrecision, child), -12);

  s_vpi_time time{};
  time.type = vpiScaledRealTime;
  vpi_get_time(process, &time);
  EXPECT_DOUBLE_EQ(time.real, 0.001);
  vpiHandle statement = vpi_handle(vpiStmt, process);
  ASSERT_NE(statement, nullptr);
  time = {};
  time.type = vpiScaledRealTime;
  vpi_get_time(statement, &time);
  EXPECT_DOUBLE_EQ(time.real, 0.001);
  talos_rt_v1_context_destroy(context);

  // If exact metadata for a physical scope is missing, do not silently use
  // an enclosing scope's different time unit.
  Fixture missing;
  installStatementDatabase(missing);
  missing.execution.dpi_scopes = scopes;
  missing.execution.dpi_scope_count = 2;
  missing.execution.dpi_time_precision = -12;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&missing.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  child = vpi_handle_by_name(childPath, nullptr);
  ASSERT_NE(child, nullptr);
  EXPECT_EQ(vpi_get(vpiTimeUnit, child), vpiUndefined);
  s_vpi_error_info error{};
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  EXPECT_STREQ(error.message, "VPI object timescale metadata is unavailable");
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, VPIIntrinsicsTraverseAndAccessLiveState) {
  Fixture fixture;
  fixture.bytecode = makeVPIBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 40;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_CONTINUE);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
            TALOS_RT_OK);
  ASSERT_EQ(frameSize, 40u);
  std::array<uint64_t, 4> planes{};
  std::memcpy(planes.data(), frame, sizeof(planes));
  EXPECT_EQ(planes[0], UINT64_C(0x123456789abcdef0));
  EXPECT_EQ(planes[1], 1u);
  EXPECT_EQ(planes[2], UINT64_C(0x30));
  EXPECT_EQ(planes[3], 0u);
  uint64_t automatic = UINT64_MAX;
  std::memcpy(&automatic, static_cast<uint8_t *>(frame) + 32,
              sizeof(automatic));
  EXPECT_NE(automatic, UINT64_MAX);
  EXPECT_NE(automatic >> 63, 0u);
  std::array<uint8_t, 9> dummy{}, automaticValue{}, automaticUnknown{};
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(context, dummy.data(), 65,
                                                automatic, 65, 0, 0,
                                                automaticValue.data()),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(context, dummy.data(), 65,
                                                automatic, 65, 1, 0,
                                                automaticUnknown.data()),
            TALOS_RT_OK);
  EXPECT_EQ(automaticValue[0], 0xf0);
  EXPECT_EQ(automaticValue[8], 1u);
  EXPECT_EQ(automaticUnknown[0], 0x30);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, AutomaticViewsPreservePartialDirectAndNBASelections) {
  auto run = [&](bool nba) {
    Fixture fixture;
    fixture.bytecode = makePartialAutomaticBytecode(nba);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(
        talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
        TALOS_RT_OK);
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_v1_process_instance_execute(
                  instance, context, TALOS_RT_TIER_BYTECODE, &action),
              TALOS_RT_OK);
    ASSERT_EQ(action.kind, TALOS_RT_FRAGMENT_CONTINUE);
    void *frame = nullptr;
    uint64_t frameSize = 0;
    ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
              TALOS_RT_OK);
    ASSERT_EQ(frameSize, 32u);
    std::array<uint64_t, 2> value{}, unknown{};
    if (nba) {
      uint64_t stable = 0;
      std::memcpy(&stable, frame, sizeof(stable));
      ASSERT_NE(stable, UINT64_MAX);
      ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
      std::array<uint8_t, 9> dummy{};
      ASSERT_EQ(talos_rt_v1_native_state_load_plane(
                    context, dummy.data(), 65, stable, 65, 0, 0,
                    reinterpret_cast<uint8_t *>(value.data())),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_native_state_load_plane(
                    context, dummy.data(), 65, stable, 65, 1, 1,
                    reinterpret_cast<uint8_t *>(unknown.data())),
                TALOS_RT_OK);
    } else {
      std::memcpy(value.data(), frame, 16);
      std::memcpy(unknown.data(), static_cast<uint8_t *>(frame) + 16, 16);
    }
    EXPECT_EQ(value[0], UINT64_C(0xfffffffffffffff8));
    EXPECT_EQ(value[1], 1u);
    EXPECT_EQ(unknown[0], UINT64_C(0x37));
    EXPECT_EQ(unknown[1], 0u);
    EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
    talos_rt_v1_context_destroy(context);
  };
  run(false);
  run(true);
}

TEST(DesignBytecode,
     AutomaticFrameReconstructionPreservesEmptyOutOfBoundsViews) {
  Fixture fixture;
  fixture.bytecode = makeAutomaticFrameLoadBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  std::array<uint8_t, 9> initial{};
  uint64_t automatic = UINT64_MAX;
  ASSERT_EQ(talos_rt_v1_native_state_alloc(context, 65, initial.data(),
                                           initial.data(), &automatic),
            TALOS_RT_OK);

  auto run = [&](int64_t offset) {
    uint64_t selected = talos_rt_v1_native_handle_offset(automatic, offset);
    ASSERT_NE(selected, UINT64_MAX);
    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(
        talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
        TALOS_RT_OK);
    void *frame = nullptr;
    uint64_t frameSize = 0;
    ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
              TALOS_RT_OK);
    ASSERT_EQ(frameSize, 32u);
    std::memcpy(frame, &selected, sizeof(selected));
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_v1_process_instance_execute(
                  instance, context, TALOS_RT_TIER_BYTECODE, &action),
              TALOS_RT_OK);
    EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
    const auto *planes = static_cast<const uint64_t *>(frame);
    EXPECT_EQ(planes[0], 0u);
    EXPECT_EQ(planes[1], 0u);
    EXPECT_EQ(planes[2], UINT64_MAX);
    EXPECT_EQ(planes[3], 1u);
    EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  };
  run(-66);
  run(65);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, NativeStaticHandlesRemainBoundedAcrossBytecodeFrames) {
  Fixture fixture;
  fixture.bytecode = makeAutomaticFrameLoadBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 65),
            TALOS_RT_OK);
  uint64_t root = talos_rt_v1_native_state_static_handle(1);
  ASSERT_NE(root, UINT64_MAX);
  std::array<uint8_t, 9> globalValue{}, globalUnknown{}, zeros{}, ones{};
  ones.fill(0xff);
  ones.back() = 1;
  uint8_t changed = 0;
  ASSERT_EQ(talos_rt_v1_native_state_store_plane(context, globalValue.data(),
                                                 65, root, 65, 0, ones.data(),
                                                 &changed),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_store_plane(context, globalUnknown.data(),
                                                 65, root, 65, 1, zeros.data(),
                                                 &changed),
            TALOS_RT_OK);

  auto run = [&](int64_t offset, uint64_t expectedValue0,
                 uint64_t expectedValue1, uint64_t expectedUnknown0,
                 uint64_t expectedUnknown1) {
    uint64_t selected = talos_rt_v1_native_handle_offset(root, offset);
    ASSERT_NE(selected, UINT64_MAX);
    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(
        talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
        TALOS_RT_OK);
    void *frame = nullptr;
    uint64_t frameSize = 0;
    ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
              TALOS_RT_OK);
    ASSERT_EQ(frameSize, 32u);
    std::memcpy(frame, &selected, sizeof(selected));
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_v1_process_instance_execute(
                  instance, context, TALOS_RT_TIER_BYTECODE, &action),
              TALOS_RT_OK);
    EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
    const auto *planes = static_cast<const uint64_t *>(frame);
    EXPECT_EQ(planes[0], expectedValue0);
    EXPECT_EQ(planes[1], expectedValue1);
    EXPECT_EQ(planes[2], expectedUnknown0);
    EXPECT_EQ(planes[3], expectedUnknown1);
    EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  };
  run(-3, UINT64_MAX - 7, 1, 7, 0);
  run(65, 0, 0, UINT64_MAX, 1);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, PackedCanonicalLoadsMatchBitwiseBoundsAndPublication) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(10);
  for (bool boundedStatic : {false, true}) {
    SCOPED_TRACE(boundedStatic);
    for (bool fourState : {false, true}) {
      for (uint32_t width : {1, 7, 8, 31, 32, 63, 64, 65, 127, 130}) {
        SCOPED_TRACE(width);
        SCOPED_TRACE(fourState);
        Fixture fixture;
        fixture.bytecode = makeAutomaticFrameLoadBytecode();
        size_t limbs = (width + 63) / 64;
        size_t resultSize = limbs * 8 * (fourState ? 2 : 1);
        auto &bytes = fixture.bytecode;
        bytes[shapeAt(bytes, 9)] =
            fourState ? TALOS_RT_DBREG_LOGIC : TALOS_RT_DBREG_BITS;
        put32(bytes, shapeAt(bytes, 9) + 4, width);
        put64(bytes, shapeAt(bytes, 9) + 8, resultSize);
        put64(bytes, functionOffset + 56, 144 + resultSize);
        instruction(bytes, codeOffset, 0, TALOS_RT_DB_LOAD_FRAME,
                    TALOS_RT_DESCRIPTOR_STORAGE, 8, 0, 0, 0, 130, 0);
        put64(bytes, 32, imageChecksum(bytes));
        fixture.execution.bytecode = bytes.data();
        fixture.execution.bytecode_size = bytes.size();
        fixture.execution.checksum = imageChecksum(bytes);
        fixture.execution.state_bit_count = 256;
        fixture.layout.frame_size = std::max<size_t>(8, resultSize);
        fixture.layout.checksum = frameChecksum(fixture.layout);
        talos_rt_context *context = nullptr;
        ASSERT_EQ(
            talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
        if (boundedStatic)
          ASSERT_EQ(
              talos_rt_v1_native_state_register_static(context, 1, 53, 130),
              TALOS_RT_OK);
        context->stateValue.assign(4, UINT64_C(0x96e1a5c387f0b42d));
        context->stateUnknown.assign(4, UINT64_C(0x1042088102044080));
        uint64_t root =
            boundedStatic ? talos_rt_v1_native_state_static_handle(1) : 0;
        uint8_t publishedValue = 0xa5, publishedUnknown = 0x3c;
        ClockConditionPublicationView publication{
            talos_rt_v1_native_handle_offset(root, 64), 8, 0, &publishedValue,
            &publishedUnknown};
        for (bool overlay : {false, true}) {
          context->observerForcesCanonicalPlane = overlay;
          context->conditionPublication = overlay ? &publication : nullptr;
          for (int64_t offset : {-3, 0, 1, 63, 129, 130, 131}) {
            // Negative flat offsets have no stable-handle representation;
            // signed partial views cross this ABI through bounded handles.
            if (!boundedStatic && offset < 0)
              continue;
            SCOPED_TRACE(offset);
            SCOPED_TRACE(overlay);
            uint64_t selected = talos_rt_v1_native_handle_offset(root, offset);
            talos_rt_process_instance_v1 *instance = nullptr;
            ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor,
                                                          &instance),
                      TALOS_RT_OK);
            void *frame = nullptr;
            uint64_t frameSize = 0;
            ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame,
                                                         &frameSize),
                      TALOS_RT_OK);
            std::memcpy(frame, &selected, sizeof(selected));
            talos_rt_fragment_action_v1 action{};
            ASSERT_EQ(talos_rt_v1_process_instance_execute(
                          instance, context, TALOS_RT_TIER_BYTECODE, &action),
                      TALOS_RT_OK);
            std::vector<uint64_t> expected(resultSize / 8, 0);
            for (uint32_t bit = 0; bit != width; ++bit) {
              int64_t source = offset + bit;
              bool valid = source >= 0 && source < (boundedStatic ? 130 : 256);
              int64_t absolute = (boundedStatic ? 53 : 0) + source;
              bool v =
                  valid &&
                  ((context->stateValue[absolute / 64] >> (absolute % 64)) & 1);
              bool x = valid ? ((context->stateUnknown[absolute / 64] >>
                                 (absolute % 64)) &
                                1)
                             : fourState;
              if (overlay && source >= 64 && source < 72) {
                v = (publishedValue >> (source - 64)) & 1;
                x = (publishedUnknown >> (source - 64)) & 1;
              }
              if (v && (fourState || !x))
                expected[bit / 64] |= uint64_t{1} << (bit % 64);
              if (fourState && x)
                expected[limbs + bit / 64] |= uint64_t{1} << (bit % 64);
            }
            std::vector<uint64_t> actual(expected.size());
            std::memcpy(actual.data(), frame, resultSize);
            EXPECT_EQ(actual, expected);
            EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance),
                      TALOS_RT_OK);
          }
        }
        context->conditionPublication = nullptr;
        talos_rt_v1_context_destroy(context);
      }
    }
  }
}

TEST(DesignBytecode, StaticHandleOffsetIDStoreAndFrameRoundTrip) {
  Fixture fixture;
  fixture.bytecode = makeStaticHandleRoundTripBytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 65),
            TALOS_RT_OK);
  uint64_t root = talos_rt_v1_native_state_static_handle(1);
  ASSERT_NE(root, UINT64_MAX);
  std::array<uint8_t, 9> initial{
      {0xf0, 0xde, 0xbc, 0x9a, 0x78, 0x56, 0x34, 0x12, 0x01}};
  std::array<uint8_t, 9> unknown{};
  uint8_t changed = 0;
  ASSERT_EQ(talos_rt_v1_native_state_store_plane(context, initial.data(), 65,
                                                 root, 65, 0, initial.data(),
                                                 &changed),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_store_plane(context, unknown.data(), 65,
                                                 root, 65, 1, unknown.data(),
                                                 &changed),
            TALOS_RT_OK);

  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
            TALOS_RT_OK);
  ASSERT_EQ(frameSize, 32u);
  std::memcpy(frame, &root, sizeof(root));
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  uint64_t selected = 0;
  uint64_t identity = 0;
  std::memcpy(&selected, frame, sizeof(selected));
  std::memcpy(&identity, static_cast<uint8_t *>(frame) + 8, sizeof(identity));
  EXPECT_EQ(selected, talos_rt_v1_native_handle_offset(root, 3));
  EXPECT_EQ(identity, root);
  std::array<uint8_t, 9> loaded{};
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(context, initial.data(), 65,
                                                root, 65, 0, 0, loaded.data()),
            TALOS_RT_OK);
  EXPECT_EQ(loaded, initial);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, StaticHandleNBARemainsBoundedAndApplies) {
  Fixture fixture;
  fixture.bytecode = makeStaticNBABytecode();
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 65),
            TALOS_RT_OK);
  uint64_t root = talos_rt_v1_native_state_static_handle(1);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
            TALOS_RT_OK);
  std::memcpy(frame, &root, sizeof(root));
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  std::array<uint8_t, 9> dummy{}, value{}, unknown{};
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(context, dummy.data(), 65, root,
                                                65, 0, 0, value.data()),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(context, dummy.data(), 65, root,
                                                65, 1, 0, unknown.data()),
            TALOS_RT_OK);
  EXPECT_EQ(value[0], 0xf0);
  EXPECT_EQ(value[7], 0x12);
  EXPECT_EQ(value[8], 1u);
  EXPECT_EQ(unknown[0], 0x30);
  EXPECT_EQ(unknown[8], 0u);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, SplitPlaneStaticNBACommitsAfterRejoin) {
  // IEEE 1800-2023 4.5, 10.4.2: an NBA issued while a VPI observer keeps the
  // runtime's own copy of the state apart from the generated planes commits
  // in the NBA region, after the observer may have left and the rejoin freed
  // that copy. The queued update names the generated planes, which outlive
  // the copy and hold every clean root's current value.
  for (uint32_t width : {8u, 65u}) {
    SCOPED_TRACE(width);
    Fixture fixture;
    fixture.bytecode = makeStaticSiteNBABytecode(width);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    std::array<uint64_t, 2> value{}, unknown{};
    auto *v = reinterpret_cast<uint8_t *>(value.data());
    auto *u = reinterpret_cast<uint8_t *>(unknown.data());
    ASSERT_EQ(talos_rt_v1_native_state_bind_shared(context, v, u, 65),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, width),
              TALOS_RT_OK);
    uint32_t fast = 0;
    talos_rt_native_schedule_plan plan{};
    plan.state_value = v;
    plan.state_unknown = u;
    plan.state_bit_count = 65;
    plan.specialization_fast = &fast;
    plan.flags = TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT;
    context->nativeSchedulePlan = &plan;
    context->nativeScheduleRunning = true;
    talos_rt_aot_observation_demand_changed_unlocked(context, true);
    ASSERT_FALSE(context->stateValue.shared());

    uint64_t root = talos_rt_v1_native_state_static_handle(1);
    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(
        talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
        TALOS_RT_OK);
    void *frame = nullptr;
    uint64_t frameSize = 0;
    ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
              TALOS_RT_OK);
    std::memcpy(frame, &root, sizeof(root));
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_v1_process_instance_execute(
                  instance, context, TALOS_RT_TIER_BYTECODE, &action),
              TALOS_RT_OK);
    ASSERT_EQ(context->scheduledNBAs.size(), 1u);
    EXPECT_EQ(context->scheduledNBAs.front().valuePlane, v);
    EXPECT_EQ(context->scheduledNBAs.front().unknownPlane, u);

    talos_rt_aot_observation_demand_changed_unlocked(context, false);
    refreshNativeStaticSpecializationFastUnlocked(context);
    ASSERT_TRUE(context->stateValue.shared());
    context->nativeScheduleRunning = false;
    ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
    EXPECT_EQ(value[0], width == 8 ? 0xf0u : UINT64_C(0x123456789abcdef0));
    EXPECT_EQ(value[1], width == 8 ? 0u : 1u);
    EXPECT_EQ(unknown[0], 0x30u);
    EXPECT_EQ(unknown[1], 0u);
    EXPECT_EQ(context->schedulerStatus, TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
    context->nativeSchedulePlan = nullptr;
    talos_rt_v1_context_destroy(context);
  }
}

// Exercise the public VPI API at a real timer dispatch and at the Pre-NBA
// delivery point. Only the generated plan and its stores are simulated here.
class BoundaryDepositTest : public testing::TestWithParam<bool> {
protected:
  Fixture fixture;
  talos_rt_context *context = nullptr;
  std::array<uint64_t, 2> value{}, unknown{};
  talos_rt_native_schedule_plan plan{};
  vpiHandle object = nullptr;
  std::vector<int> changes;

  void SetUp() override {
    if (GetParam())
      fixture.execution.flags |= TALOS_RT_EXECUTION_TWO_STATE;
    fixture.execution.flags |= TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    plan.flags = TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE |
                 TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT;
    plan.state_value = reinterpret_cast<uint8_t *>(value.data());
    plan.state_unknown =
        GetParam() ? nullptr : reinterpret_cast<uint8_t *>(unknown.data());
    plan.state_bit_count = fixture.execution.state_bit_count;
    ASSERT_EQ(talos_rt_v1_native_state_bind_shared(context, plan.state_value,
                                                   plan.state_unknown,
                                                   plan.state_bit_count),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 65),
              TALOS_RT_OK);
    context->nativeSchedulePlan = &plan;
    context->nativeScheduleNodes.resize(1);
    context->nativeScheduleReadyNodes.resize(1);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    object = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(object, nullptr);
  }

  void TearDown() override {
    if (context) {
      talos_rt_v1_vpi_shutdown(context);
      context->scheduledProcesses.clear();
      context->nativeSchedulePlan = nullptr;
      talos_rt_v1_context_destroy(context);
    }
  }

  void timer(std::function<void()> body, bool periodic = false) {
    s_vpi_time now{};
    now.type = vpiSimTime;
    s_cb_data cb{};
    cb.reason = cbAfterDelay;
    cb.time = &now;
    cb.user_data = reinterpret_cast<PLI_BYTE8 *>(&body);
    cb.cb_rtn = [](p_cb_data data) -> PLI_INT32 {
      (*reinterpret_cast<std::function<void()> *>(data->user_data))();
      return 0;
    };
    ASSERT_NE(vpi_register_cb(&cb), nullptr);
    ContextTransaction transaction(context);
    if (periodic) {
      NativeAOTContextScope active(context);
      NativeAOTMutexScope lock(context);
      // The callback takes a lease, so the loop hands the slot back.
      ASSERT_EQ(talos_rt_v1_scheduler_enter_periodic_aot(
                    context, context->schedulerTime),
                TALOS_RT_TIER_UNAVAILABLE);
    } else {
      ContextMutexLock lock(context);
      ASSERT_EQ(talos_rt_vpi_dispatch_time_callbacks_unlocked(context),
                TALOS_RT_OK);
    }
    EXPECT_EQ(context->schedulerStatus, TALOS_RT_OK);
  }

  void deliver() {
    ContextTransaction transaction(context);
    ContextMutexLock lock(context);
    ASSERT_TRUE(
        talos_rt_vpi_sync_due_unlocked(context, TALOS_RT_VPI_SYNC_PRE_NBA));
    ASSERT_EQ(talos_rt_vpi_dispatch_sync_callbacks_unlocked(
                  context, TALOS_RT_VPI_SYNC_PRE_NBA),
              TALOS_RT_OK);
    ASSERT_TRUE(talos_rt_vpi_deliver_changes_unlocked(context));
    EXPECT_EQ(context->schedulerStatus, TALOS_RT_OK);
  }

  void watch() {
    s_vpi_time now{};
    now.type = vpiSimTime;
    s_vpi_value format{};
    format.format = vpiIntVal;
    s_cb_data cb{};
    cb.reason = cbValueChange;
    cb.time = &now;
    cb.obj = object;
    cb.value = &format;
    cb.user_data = reinterpret_cast<PLI_BYTE8 *>(&changes);
    cb.cb_rtn = [](p_cb_data data) -> PLI_INT32 {
      reinterpret_cast<std::vector<int> *>(data->user_data)
          ->push_back(data->value->value.integer);
      return 0;
    };
    ASSERT_NE(vpi_register_cb(&cb), nullptr);
  }

  int read() {
    s_vpi_value data{};
    data.format = vpiIntVal;
    vpi_get_value(object, &data);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return data.value.integer;
  }

  int release() {
    s_vpi_value data{};
    data.format = vpiIntVal;
    vpi_put_value(object, &data, nullptr, vpiReleaseFlag);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return data.value.integer;
  }

  // Change only the high bit's value in two-state mode, or only its
  // unknown bit in four-state mode (1 to Z).
  vpiHandle put(PLI_INT32 mode, bool changeHigh = false, unsigned delay = 0) {
    s_vpi_vecval bits[3]{};
    bits[0].aval = 7;
    bits[2].aval = !changeHigh;
    bits[2].bval = changeHigh && !GetParam();
    s_vpi_value data{};
    data.format = vpiVectorVal;
    data.value.vector = bits;
    s_vpi_time now{};
    now.type = vpiSimTime;
    now.low = delay;
    auto event = vpi_put_value(object, &data, &now, mode);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return event;
  }

  void expectEnqueue(bool split) {
    timer([&] {
      auto event = put(vpiInertialDelay | vpiReturnEvent);
      ASSERT_NE(event, nullptr);
      EXPECT_EQ(context->nativeStateSharingRevokedByVPI, split);
      vpi_put_value(event, nullptr, nullptr, vpiCancelEvent);
    });
  }
  void expectSharedAtEnqueue() { expectEnqueue(/*split=*/false); }
  void expectSplitAtEnqueue() { expectEnqueue(/*split=*/true); }

  void expectSplitHighBit() {
    EXPECT_FALSE(context->stateValue.shared());
    EXPECT_TRUE(context->nativeStateSharingRevokedByVPI);
    EXPECT_EQ(value[0], 7u);
    EXPECT_EQ(value[1], GetParam() ? 0u : 1u);
    EXPECT_EQ(unknown[1], GetParam() ? 0u : 1u);
  }
};

INSTANTIATE_TEST_SUITE_P(PlaneModes, BoundaryDepositTest, testing::Bool());

TEST_P(BoundaryDepositTest, R2ReadWordFirst) {
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 2, 59, 3),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 3, 63, 2),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_aot_prepare_vpi_mutation_unlocked(context), TALOS_RT_OK);
  constexpr uint64_t lo = 0x1234;
  constexpr uint64_t outside = 0x4321;
  // Selection [64:57], low to high: clean 0:1, transient 2:4,
  // clean 5, persistent 6:7. Each dirty source disagrees with generated.
  value[0] = lo | (uint64_t{0x23} << 57);
  value[1] = 0;
  unknown[0] = GetParam() ? 0 : uint64_t{0x02} << 57;
  context->stateValue[0] = outside | (uint64_t{0x5c} << 57);
  context->stateValue[1] = 1;
  context->stateUnknown[0] = GetParam() ? 0 : uint64_t{0x58} << 57;
  context->stateUnknown[1] = GetParam() ? 0 : 1;
  markNativeDirtyRootUnlocked(context, 2, false);
  markNativeDirtyRootUnlocked(context, 3, true);
  uint64_t x = 0, b = 0;
  ASSERT_EQ(talos_rt_read_state_word(context, 57, 8, true, &b, &x),
            TALOS_RT_OK);
  EXPECT_EQ(b, 0xffu);
  EXPECT_EQ(x, GetParam() ? 0u : 0xdau);
  EXPECT_EQ(context->stateValue[0] & ((uint64_t{1} << 57) - 1), outside);
  EXPECT_EQ(value[0], lo | (uint64_t{0x23} << 57));
  EXPECT_EQ(value[1], 0u);
  // Subsequent generated store, followed by a subrange reference.
  value[0] ^= uint64_t{1} << 62;
  uint8_t rv = 0, rx = 0;
  ASSERT_EQ(talos_rt_vpi_state_read(context,
                                    talos_rt_v1_native_state_static_handle(1),
                                    57, 8, &rv, &rx),
            TALOS_RT_OK);
  EXPECT_EQ(rv, 0xdfu);
  EXPECT_EQ(rx, GetParam() ? 0u : 0xdau);

  // A partial hand-back crosses the limb boundary. Releasing the high
  // three bits can export the entire enclosing root, including the clean
  // low bits neither reader touched. Exercise the internal range API here.
  talos_rt_design_cursor_v1 cursor{};
  constexpr std::string_view name = "top.value";
  ASSERT_EQ(
      talos_rt_v1_design_lookup(&fixture.execution,
                                reinterpret_cast<const uint8_t *>(name.data()),
                                name.size(), &cursor),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_release_design_slice(context, cursor, 62, 3), TALOS_RT_OK);
  EXPECT_EQ(value[0], lo | (uint64_t{0x5f} << 57));
  EXPECT_EQ(value[1], 1u);
  EXPECT_EQ(unknown[0], GetParam() ? 0u : uint64_t{0x5a} << 57);
  EXPECT_EQ(unknown[1], GetParam() ? 0u : 1u);
}

TEST_P(BoundaryDepositTest, R2ScopedPartial) {
  context->nativeScopedWrite = std::make_unique<NativeScopedWriteState>();
  ASSERT_EQ(talos_rt_aot_prepare_vpi_mutation_unlocked(context), TALOS_RT_OK);
  // Release takes the first generated store. The scoped watch must then
  // seed its publication image again after the next silent store.
  value = {7, 0};
  timer([&] {
    EXPECT_EQ(release(), 7);
    EXPECT_EQ(context->stateValue[0], 7u);
  });
  value = {0, 0};
  timer([&] { watch(); });
  EXPECT_EQ(context->stateValue[0], 0u);
  // Simulate only bit 3 being published to both images.
  {
    ContextTransaction tx(context);
    ContextMutexLock lock(context);
    value[0] |= 8;
    context->stateValue[0] |= 8;
    ASSERT_TRUE(talos_rt_vpi_capture_change_unlocked(context, 0));
    ASSERT_TRUE(talos_rt_vpi_deliver_changes_unlocked(context));
  }
  EXPECT_EQ(changes, std::vector<int>({8}));
}

TEST_P(BoundaryDepositTest, R2Release) {
  // A procedural variable keeps its current value even on a release
  // with no remaining force (IEEE 1800-2023 10.6.2 and 38.34,
  // lrm-2023.txt:16488-16493,73569-73573,73601-73603,73617-73618).
  value = {1, 0};
  ASSERT_EQ(talos_rt_aot_prepare_vpi_mutation_unlocked(context), TALOS_RT_OK);
  value = {0, 0};
  timer([&] {
    EXPECT_EQ(read(), 0);
    EXPECT_EQ(release(), 0);
    EXPECT_EQ(value[0], 0u);
    EXPECT_EQ(read(), 0);
  });
}

TEST_P(BoundaryDepositTest, SplitReadAndWatchAfterSilentStore) {
  // A timer observes the fall even before the ordinary scheduler import.
  // A lease acquired here must preserve that value for the watch baseline
  // (IEEE 1800-2023 38.15, 38.36.1, lrm-2023.txt:71845-71849,74040-74048).
  value = {7, 1};
  ASSERT_EQ(talos_rt_aot_prepare_vpi_mutation_unlocked(context), TALOS_RT_OK);
  ASSERT_FALSE(context->stateValue.shared());
  value = {};
  timer(
      [&] {
        EXPECT_EQ(read(), 0);
        s_vpi_time now{};
        now.type = vpiSimTime;
        s_cb_data cb{};
        cb.reason = cbNBASynch;
        cb.time = &now;
        cb.cb_rtn = [](p_cb_data) -> PLI_INT32 { return 0; };
        ASSERT_NE(vpi_register_cb(&cb), nullptr);
        ASSERT_TRUE(context->vpiObservationDemand);
        EXPECT_EQ(read(), 0);
        // Check the leased image before the watch can seed it independently.
        EXPECT_EQ(context->stateValue[0], 0u);
        EXPECT_EQ(context->stateValue[1], 0u);
        watch();
      },
      /*periodic=*/true);
  deliver();
  timer([&] { put(vpiNoDelay); });
  EXPECT_EQ(changes, std::vector<int>({7}));
}

TEST_P(BoundaryDepositTest, SplitWatchTakesOwnershipBeforeFirstRead) {
  value = {7, 1};
  ASSERT_EQ(talos_rt_aot_prepare_vpi_mutation_unlocked(context), TALOS_RT_OK);
  value = {};
  timer([&] {
    watch();
    ASSERT_TRUE(nativeStaticRootMarkedDirty(context, 1));
    EXPECT_EQ(read(), 0);
    put(vpiNoDelay);
  });
  EXPECT_EQ(changes, std::vector<int>({7}));
}

TEST_P(BoundaryDepositTest, SplitReadProtectsDirtyBitsAndSuspendedWriter) {
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 2, 1, 1),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 3, 3, 1),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_aot_prepare_vpi_mutation_unlocked(context), TALOS_RT_OK);
  context->nativeRangeSync = std::make_unique<NativeRangeSync>(65);
  auto &sync = *context->nativeRangeSync;
  sync.synchronized();
  sync.enter(NativeRangeSync::whole);
  value = {5, 1};
  if (!GetParam())
    unknown[0] = 4;
  auto previous = sync.suspend(true);
  context->stateValue[0] = 10;
  markNativeDirtyRootUnlocked(context, 2, false);
  markNativeDirtyRootUnlocked(context, 3, true);
  // A static reference in a VPI frame and a cached word see the same
  // mixture of clean and runtime-owned bits.
  uint8_t ref = 0, refUnknown = 0;
  EXPECT_EQ(talos_rt_vpi_state_read(context,
                                    talos_rt_v1_native_state_static_handle(1),
                                    0, 4, &ref, &refUnknown),
            TALOS_RT_OK);
  EXPECT_EQ(ref, 15u);
  EXPECT_EQ(refUnknown, GetParam() ? 0u : 4u);
  uint64_t bits = 0, x = 0;
  EXPECT_EQ(talos_rt_read_state_word(context, 0, 4, true, &bits, &x),
            TALOS_RT_OK);
  EXPECT_EQ(bits, 15u);
  EXPECT_EQ(x, GetParam() ? 0u : 4u);
  EXPECT_EQ(value[0], 5u);
  EXPECT_EQ(context->stateValue[1], 0u);
  EXPECT_EQ(sync.statistics().wholeImports, 0u);
  EXPECT_FALSE(sync.runningUnsuspended());
  EXPECT_TRUE(importGeneratedPlanesUnlocked(context));
  EXPECT_EQ(context->stateValue[1], 1u);
  EXPECT_EQ(value[0], 15u);
  sync.resume(previous);
  sync.leave(true);
}

TEST_P(BoundaryDepositTest, ChangingDepositPublishesOnceToArmedReceiver) {
  talos_rt_process_instance_v1 actor{};
  const talos_rt_static_fanout_entry rising{
      1, 0, 0, TALOS_RT_WAIT_EDGE_POSEDGE, 0, TALOS_RT_FANOUT_RUNTIME, 0,
      1, 0, 0};
  context->nativeScheduleFanoutEntries = &rising;
  context->nativeScheduleFanoutEntryCount = 1;
  context->nativeScheduleActors = {&actor};
  context->nativeScheduleActorIndices = {0};
  auto &receiver = context->scheduledProcesses.emplace_back();
  receiver.instance = &actor;
  receiver.started = true;
  receiver.token = 1;
  receiver.suspendKind = TALOS_RT_SUSPEND_EDGE;
  context->signalDiagnosticsEnabled = true;
  timer([&] {
    const auto epoch = context->schedulerEpoch;
    const auto publications = context->signalDiagnostics.publications;
    EXPECT_FALSE(context->nativeScheduleReadyNodes.test(0));
    put(vpiNoDelay);
    EXPECT_EQ(read(), 7);
    EXPECT_EQ(value, (std::array<uint64_t, 2>{7, 1}));
    EXPECT_TRUE(context->stateValue.shared());
    EXPECT_TRUE(context->stateUnknown.shared());
    EXPECT_FALSE(context->nativeScheduleDirtyRootsPresent);
    EXPECT_FALSE(context->nativeScheduleExternalWritePending);
    EXPECT_TRUE(receiver.signalTriggered);
    EXPECT_TRUE(context->nativeScheduleReadyNodes.test(0));
    EXPECT_EQ(context->schedulerEpoch, epoch + 1);
    EXPECT_EQ(context->signalDiagnostics.publications, publications + 1);
    put(vpiNoDelay);
    EXPECT_EQ(context->schedulerEpoch, epoch + 1);
    EXPECT_EQ(context->signalDiagnostics.publications, publications + 1);
  });
  context->scheduledProcesses.clear();
}

// Register through the runtime's ordinary wait indexes, including the shared
// latch of an event OR (IEEE 1800-2023 9.4.2.1, lrm-2023.txt:14841-14846).
struct DepositWait {
  talos_rt_context *context;
  uint64_t token;
  bool design = false;
  std::vector<std::unique_ptr<SignalSubscription>> subscriptions{};
  std::unique_ptr<SignalWaitLatch> latch{};

  ~DepositWait() {
    talos_rt_unregister_signal_wait_unlocked(context, subscriptions, token,
                                             design);
  }

  bool arm(talos_rt_wait_entry_v1 first, talos_rt_wait_entry_v1 second = {},
           uint32_t flags = 0) {
    struct {
      talos_rt_wait_record_v1 wait;
      talos_rt_wait_entry_v1 entries[2];
    } record{{TALOS_RT_VERSION,
              first.edge == TALOS_RT_WAIT_EDGE_CHANGE ? TALOS_RT_SUSPEND_CHANGE
                                                      : TALOS_RT_SUSPEND_EDGE,
              flags, second.reserved ? 2u : 1u,
              flags & TALOS_RT_WAIT_CLOCK_OCCURRENCE ? 1u : 0u, 0},
             {first, second}};
    return talos_rt_register_signal_wait_unlocked(
        context, &record.wait, subscriptions, latch, token, design);
  }
};

TEST_P(BoundaryDepositTest, DirectWaitsKeepBothPlanesAndEveryPublication) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  context->signalDiagnosticsEnabled = true;
  auto low = talos_rt_v1_native_state_static_handle(1);
  auto high = talos_rt_stable_handle_offset(low, 64);
  DepositWait either{context, 1}, falling{context, 2}, both{context, 3},
      change{context, 4};
  ASSERT_TRUE(either.arm({low, TALOS_RT_WAIT_EDGE_POSEDGE, 1},
                         {high, TALOS_RT_WAIT_EDGE_NEGEDGE, 1}));
  ASSERT_TRUE(falling.arm({high, TALOS_RT_WAIT_EDGE_NEGEDGE, 1}));
  ASSERT_TRUE(both.arm({high, TALOS_RT_WAIT_EDGE_BOTH, 1}));
  ASSERT_TRUE(change.arm({low, TALOS_RT_WAIT_EDGE_CHANGE, 65}));
  timer([&] {
    put(vpiNoDelay);
    EXPECT_TRUE(context->stateValue.shared());
    EXPECT_TRUE(either.latch->triggered);
    EXPECT_FALSE(falling.latch->triggered);
    EXPECT_TRUE(both.latch->triggered);
    EXPECT_TRUE(change.latch->triggered);
    EXPECT_EQ(context->nativePollCandidates.size(), 3u);
    // 1 -> 0 or 1 -> Z on the last bit, with the first wait still latched.
    auto generation = context->schedulerSelectionGeneration;
    put(vpiNoDelay, true);
    EXPECT_TRUE(context->stateUnknown.shared());
    EXPECT_TRUE(falling.latch->triggered);
    EXPECT_EQ(context->schedulerSelectionGeneration, generation + 1);
    EXPECT_EQ(context->signalDiagnostics.subscribersExamined, 10u);
    EXPECT_FALSE(context->nativeStateSharingRevokedByVPI);
  });
}

TEST_P(BoundaryDepositTest, ScheduledPutWakesWaitInstalledAfterEnqueue) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  auto low = talos_rt_v1_native_state_static_handle(1);
  DepositWait first{context, 1}, late{context, 2};
  ASSERT_TRUE(first.arm({low, TALOS_RT_WAIT_EDGE_POSEDGE, 1}));
  timer([&] {
    ASSERT_NE(put(vpiInertialDelay | vpiReturnEvent), nullptr);
    EXPECT_TRUE(context->stateValue.shared());
    EXPECT_FALSE(first.latch->triggered);
  });
  ASSERT_TRUE(late.arm({low, TALOS_RT_WAIT_EDGE_CHANGE, 1}));
  deliver();
  EXPECT_TRUE(context->stateValue.shared());
  EXPECT_TRUE(first.latch->triggered);
  EXPECT_TRUE(late.latch->triggered);
  EXPECT_EQ(context->nativePollCandidates.size(), 2u);
}

TEST_P(BoundaryDepositTest, EqualWatchedPutRechecksBothPlanesAtDelivery) {
  value = {7, 1};
  context->nativeScopedWrite = std::make_unique<NativeScopedWriteState>();
  timer([&] {
    watch();
    ASSERT_TRUE(context->stateValue.shared());
    auto epoch = context->schedulerEpoch;
    put(vpiNoDelay);
    EXPECT_TRUE(context->stateValue.shared());
    EXPECT_EQ(context->schedulerEpoch, epoch);
    ASSERT_NE(put(vpiInertialDelay | vpiReturnEvent), nullptr);
    EXPECT_TRUE(context->stateValue.shared());
  });
  deliver();
  EXPECT_TRUE(context->stateValue.shared());
  EXPECT_TRUE(changes.empty());
  timer([&] { put(vpiNoDelay, true); });
  expectSplitHighBit();
}

TEST_P(BoundaryDepositTest, DirectWaitCannotHideDesignWaitAtDelivery) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  auto low = talos_rt_v1_native_state_static_handle(1);
  DepositWait native{context, 1}, design{context, 2, true};
  ASSERT_TRUE(native.arm({low, TALOS_RT_WAIT_EDGE_POSEDGE, 1}));
  timer([&] {
    ASSERT_NE(put(vpiInertialDelay | vpiReturnEvent), nullptr);
    EXPECT_TRUE(context->stateValue.shared());
  });
  ASSERT_TRUE(design.arm({low, TALOS_RT_WAIT_EDGE_CHANGE, 1}));
  deliver();
  EXPECT_TRUE(context->nativeStateSharingRevokedByVPI);
  EXPECT_TRUE(native.latch->triggered);
  EXPECT_TRUE(design.latch->triggered);
}

static void registerComputedWait(DepositWait &computed, uint64_t low) {
  struct {
    talos_rt_computed_wait_record_v1 wait{};
    talos_rt_computed_dependency_v1 dependency{};
  } record;
  record.wait.dependency_count = 1;
  record.wait.dependencies_offset = sizeof(record.wait);
  record.dependency = {low, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL, 1};
  ASSERT_TRUE(talos_rt_register_computed_signal_wait_unlocked(
      computed.context, &record.wait, computed.token, computed.design,
      computed.subscriptions, computed.latch));
}

TEST_P(BoundaryDepositTest, DirectWaitCannotHideComputedWait) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL |
                TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS |
                TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS;
  auto low = talos_rt_v1_native_state_static_handle(1);
  DepositWait direct{context, 1}, computed{context, 2};
  ASSERT_TRUE(direct.arm({low, TALOS_RT_WAIT_EDGE_CHANGE, 1}));
  expectSharedAtEnqueue();
  registerComputedWait(computed, low);
  expectSplitAtEnqueue();
}

TEST_P(BoundaryDepositTest, EqualPutWithDesignObserverCanBecomeAChange) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  value = {7, 1};
  DepositWait computed{context, 1, true};
  registerComputedWait(computed, talos_rt_v1_native_state_static_handle(1));
  timer([&] {
    ASSERT_NE(put(vpiInertialDelay | vpiReturnEvent), nullptr);
    EXPECT_TRUE(context->stateValue.shared());
  });
  // The event still owes a write. A generated store intervenes.
  value[1] = 0;
  deliver();
  EXPECT_TRUE(context->nativeStateSharingRevokedByVPI);
  EXPECT_EQ(value[1], 1u);
}

TEST_P(BoundaryDepositTest, DirectWaitRequiresRuntimeCalendarWalk) {
  DepositWait wait{context, 1};
  ASSERT_TRUE(wait.arm({talos_rt_v1_native_state_static_handle(1),
                        TALOS_RT_WAIT_EDGE_POSEDGE, 1}));
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  expectSharedAtEnqueue();
  plan.flags &= ~TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  expectSplitAtEnqueue();
}

TEST_P(BoundaryDepositTest, LevelWaitNeedsPublicationValue) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  expectSharedAtEnqueue();
  DepositWait wait{context, 1};
  ASSERT_TRUE(wait.arm(
      {talos_rt_v1_native_state_static_handle(1), TALOS_RT_WAIT_EDGE_CHANGE, 1},
      {}, TALOS_RT_WAIT_LEVEL_TRUE));
  expectSplitAtEnqueue();
}

TEST_P(BoundaryDepositTest, ConditionalWaitNeedsPublicationValue) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  expectSharedAtEnqueue();
  auto low = talos_rt_v1_native_state_static_handle(1);
  DepositWait wait{context, 1};
  ASSERT_TRUE(wait.arm(
      {low, TALOS_RT_WAIT_EDGE_POSEDGE, 1},
      {talos_rt_stable_handle_offset(low, 1), TALOS_RT_WAIT_EDGE_NONE, 1},
      TALOS_RT_WAIT_EDGE_IFF));
  timer([&] { put(vpiNoDelay); });
  EXPECT_TRUE(context->nativeStateSharingRevokedByVPI);
}

TEST_P(BoundaryDepositTest, ClockOccurrenceNeedsSeparateHistory) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  auto low = talos_rt_v1_native_state_static_handle(1);
  talos_rt_process_instance_v1 actor{};
  auto &receiver = context->scheduledProcesses.emplace_back();
  receiver.instance = &actor;
  receiver.started = true;
  receiver.token = 1;
  context->scheduledProcessIndices[receiver.token] = 0;
  expectSharedAtEnqueue();
  DepositWait wait{context, receiver.token};
  ASSERT_TRUE(wait.arm({low, TALOS_RT_WAIT_EDGE_POSEDGE, 1}, {},
                       TALOS_RT_WAIT_CLOCK_OCCURRENCE));
  timer([&] { put(vpiNoDelay); });
  EXPECT_TRUE(context->nativeStateSharingRevokedByVPI);
  EXPECT_TRUE(receiver.signalTriggered);
}

TEST_P(BoundaryDepositTest, WatchedOverlapHasAnotherPublicationIdentity) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 2, 64, 1),
            TALOS_RT_OK);
  DepositWait wait{context, 1};
  ASSERT_TRUE(wait.arm({talos_rt_v1_native_state_static_handle(2),
                        TALOS_RT_WAIT_EDGE_CHANGE, 1}));
  expectSplitAtEnqueue();
}

TEST_P(BoundaryDepositTest, NeighboringRootDoesNotOverlap) {
  plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  auto low = talos_rt_v1_native_state_static_handle(1);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 2, 65, 1),
            TALOS_RT_OK);
  DepositWait wait{context, 1}, neighbor{context, 2};
  ASSERT_TRUE(wait.arm({low, TALOS_RT_WAIT_EDGE_CHANGE, 65}));
  ASSERT_TRUE(neighbor.arm({talos_rt_v1_native_state_static_handle(2),
                            TALOS_RT_WAIT_EDGE_CHANGE, 1}));
  timer([&] { put(vpiNoDelay); });
  EXPECT_TRUE(context->stateValue.shared());
  EXPECT_TRUE(wait.latch->triggered);
  EXPECT_FALSE(neighbor.latch->triggered);
}

// These observe a change outside the signal's own subscriptions, so a direct
// wait beside them must not hide them.
TEST_P(BoundaryDepositTest, IndependentConsumerRefusesSharing) {
  const auto low = talos_rt_v1_native_state_static_handle(1);
  const std::pair<const char *, std::function<void()>> consumers[] = {
      {"none", [] {}},
      {"saif", [&] { context->saif = std::make_shared<SAIFState>(); }},
      {"coverage",
       [&] { context->coverage = std::make_unique<CoverageState>(); }},
      {"exact event",
       [&] {
         context->exactEvents = std::make_unique<ExactEventFeatureState>();
       }},
      {"observed writer",
       [&] {
         context->observedWriters = std::make_unique<NativeObservedWriters>();
       }},
      {"observer", [&] { context->observerDepth = 1; }},
      {"canonical plane",
       [&] { context->observerForcesCanonicalPlane = true; }},
      {"snapshot", [&] { context->signalValueSnapshots[low] = {1, 0, 0}; }},
      {"native computed",
       [&] { context->pendingNativeComputedWaiters.push_back(1); }},
      {"design computed",
       [&] { context->pendingDesignComputedWaiters.push_back(1); }}};
  for (const auto &[name, install] : consumers) {
    SCOPED_TRACE(name);
    // A split lasts for the context, so every consumer gets its own.
    TearDown();
    SetUp();
    plan.flags |= TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
    DepositWait wait{context, 1};
    ASSERT_TRUE(wait.arm({low, TALOS_RT_WAIT_EDGE_POSEDGE, 1}));
    timer([&, &install = install] {
      install();
      auto event = put(vpiInertialDelay | vpiReturnEvent);
      ASSERT_NE(event, nullptr);
      EXPECT_EQ(context->nativeStateSharingRevokedByVPI,
                name != consumers[0].first);
      vpi_put_value(event, nullptr, nullptr, vpiCancelEvent);
      context->saif.reset();
      context->coverage.reset();
      context->exactEvents.reset();
      context->observedWriters.reset();
      context->observerDepth = 0;
      context->observerForcesCanonicalPlane = false;
      context->signalValueSnapshots.clear();
      context->pendingNativeComputedWaiters.clear();
      context->pendingDesignComputedWaiters.clear();
    });
  }
}

TEST_P(BoundaryDepositTest, PeriodicClockRequiresEqualImmediateDeposit) {
  value = {7, 1};
  context->nativePeriodicClockActorSlots.push_back(0);
  timer([&] {
    auto epoch = context->schedulerEpoch;
    put(vpiNoDelay);
    EXPECT_TRUE(context->stateValue.shared());
    EXPECT_EQ(context->schedulerEpoch, epoch);
    put(vpiNoDelay, true);
    expectSplitHighBit();
  });
}

TEST_P(BoundaryDepositTest, YieldedCoordinatorRequiresEqualityAtDelivery) {
  value = {7, 1};
  auto epoch = context->schedulerEpoch;
  timer([&] { ASSERT_NE(put(vpiInertialDelay | vpiReturnEvent), nullptr); });
  context->nativeScheduleCoordinatorYielded = true;
  deliver();
  EXPECT_TRUE(context->stateValue.shared());
  EXPECT_EQ(context->schedulerEpoch, epoch);
  context->nativeScheduleCoordinatorYielded = false;
  timer([&] {
    ASSERT_NE(put(vpiInertialDelay | vpiReturnEvent, true), nullptr);
  });
  EXPECT_TRUE(context->stateValue.shared());
  context->nativeScheduleCoordinatorYielded = true;
  deliver();
  expectSplitHighBit();
}

TEST_P(BoundaryDepositTest, EnqueueRechecksWatchBeforeDelivery) {
  context->nativeScopedWrite = std::make_unique<NativeScopedWriteState>();
  vpiHandle event = nullptr;
  timer([&] {
    event = put(vpiInertialDelay | vpiReturnEvent);
    ASSERT_NE(event, nullptr);
    EXPECT_EQ(vpi_get(vpiScheduled, event), 1);
    EXPECT_TRUE(context->stateValue.shared());
    EXPECT_EQ(read(), 0);
    watch();
    EXPECT_TRUE(context->stateValue.shared());
    EXPECT_FALSE(context->vpiObservationDemand);
    EXPECT_FALSE(context->nativeScheduleDirtyRootsPresent);
  });
  EXPECT_TRUE(changes.empty());
  deliver();
  EXPECT_EQ(vpi_get(vpiScheduled, event), 0);
  EXPECT_TRUE(context->nativeStateSharingRevokedByVPI);
  EXPECT_EQ(read(), 7);
  EXPECT_EQ(changes, std::vector<int>({7}));
}

TEST_P(BoundaryDepositTest, PeriodicReservationAllowsOnlySameSlotEnqueue) {
  context->nativePeriodicClockActorSlots.push_back(0);
  timer([&] {
    auto sameSlot = put(vpiInertialDelay | vpiReturnEvent);
    ASSERT_NE(sameSlot, nullptr);
    EXPECT_TRUE(context->stateValue.shared());
    EXPECT_EQ(read(), 0);
    // Cancellation frees the handle (38.34, lrm-2023.txt:73582-73588).
    EXPECT_EQ(vpi_get(vpiScheduled, sameSlot), 1);
    vpi_put_value(sameSlot, nullptr, nullptr, vpiCancelEvent);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_FALSE(context->nextVPISyncCallback);
    EXPECT_EQ(read(), 0);
    EXPECT_TRUE(context->stateValue.shared());
    auto future = put(vpiInertialDelay | vpiReturnEvent, false, 1);
    ASSERT_NE(future, nullptr);
    EXPECT_TRUE(context->vpiObservationDemand);
    EXPECT_FALSE(context->stateValue.shared());
    EXPECT_TRUE(context->nativeStateSharingRevokedByVPI);
    EXPECT_EQ(read(), 0);
    vpi_put_value(future, nullptr, nullptr, vpiCancelEvent);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_FALSE(context->nextVPISyncCallback);
    EXPECT_FALSE(context->vpiObservationDemand);
    EXPECT_FALSE(context->stateValue.shared());
  });
}

TEST(DesignBytecode, SplitDesignWriteStartsFromGeneratedPlanes) {
  // IEEE 1800-2023 38.34, 9.4.2: while a VPI observer keeps the runtime's own
  // copy of the state apart, the bound generated planes hold a clean root's
  // current value. A design write compares top.value (bits 0-64 of a 128-bit
  // root) with that value, and a deposit then hands the whole root back to
  // the generated planes. Here the generated planes hold 7 in top.value and
  // 0xabc above it, from stores the copy (all 0) has not seen. Writing 0 is a
  // change; writing 5 must keep the bits above top.value.
  struct Case {
    uint64_t put, expected;
  };
  for (Case testCase : {Case{0, 0}, Case{5, 5}}) {
    SCOPED_TRACE(testCase.put);
    Fixture fixture;
    fixture.execution.state_bit_count = 128;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    std::array<uint64_t, 2> value{}, unknown{};
    auto *v = reinterpret_cast<uint8_t *>(value.data());
    auto *u = reinterpret_cast<uint8_t *>(unknown.data());
    ASSERT_EQ(talos_rt_v1_native_state_bind_shared(context, v, u, 128),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 128),
              TALOS_RT_OK);
    uint32_t fast = 0;
    talos_rt_native_schedule_plan plan{};
    plan.state_value = v;
    plan.state_unknown = u;
    plan.state_bit_count = 128;
    plan.specialization_fast = &fast;
    plan.flags = TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE |
                 TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT;
    context->nativeSchedulePlan = &plan;
    context->nativeScheduleRunning = true;
    talos_rt_aot_observation_demand_changed_unlocked(context, true);
    ASSERT_FALSE(context->stateValue.shared());
    value = {7, 0xabc};

    static constexpr std::string_view name = "top.value";
    talos_rt_design_cursor_v1 cursor{};
    ASSERT_EQ(talos_rt_v1_design_lookup(
                  &fixture.execution,
                  reinterpret_cast<const uint8_t *>(name.data()), name.size(),
                  &cursor),
              TALOS_RT_OK);
    std::array<uint64_t, 2> put{testCase.put, 0}, putUnknown{};
    ASSERT_EQ(talos_rt_v1_design_write(context, cursor, put.data(),
                                       putUnknown.data(), 65),
              TALOS_RT_OK);
    EXPECT_EQ(value[0], testCase.expected);
    EXPECT_EQ(value[1], 0xabcu);
    EXPECT_EQ(context->stateValue[0], testCase.expected);
    EXPECT_EQ(context->schedulerStatus, TALOS_RT_OK);
    context->nativeScheduleRunning = false;
    context->nativeSchedulePlan = nullptr;
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, SplitArgumentRefUsesGeneratedPlanes) {
  // IEEE 1800-2023 13.5.2, 9.4.2: a ref argument designates the variable
  // itself. While a VPI observer keeps the runtime's own copy of the state
  // apart, the bound generated planes hold a clean root's current value: here
  // 0x5a, from a store the copy (still 0) has not seen. A load through the
  // reference reads 0x5a. A store of 0x5a changes nothing and wakes no
  // @(top.value); a store of 0 is a change and wakes it.
  struct Case {
    bool store;
    uint64_t put;
    bool wakes;
  };
  for (Case testCase :
       {Case{false, 0, false}, Case{true, 0x5a, false}, Case{true, 0, true}}) {
    SCOPED_TRACE(testCase.store ? testCase.put : UINT64_MAX);
    Fixture fixture;
    fixture.bytecode = makeArgumentRefBytecode(testCase.store);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    fixture.layout.frame_size = 64;
    fixture.layout.checksum = frameChecksum(fixture.layout);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    std::array<uint64_t, 2> value{}, unknown{};
    auto *v = reinterpret_cast<uint8_t *>(value.data());
    auto *u = reinterpret_cast<uint8_t *>(unknown.data());
    ASSERT_EQ(talos_rt_v1_native_state_bind_shared(context, v, u, 65),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 65),
              TALOS_RT_OK);
    uint32_t fast = 0;
    talos_rt_native_schedule_plan plan{};
    plan.state_value = v;
    plan.state_unknown = u;
    plan.state_bit_count = 65;
    plan.specialization_fast = &fast;
    plan.flags = TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT;
    context->nativeSchedulePlan = &plan;
    context->nativeScheduleRunning = true;
    talos_rt_aot_observation_demand_changed_unlocked(context, true);
    ASSERT_FALSE(context->stateValue.shared());
    value[0] = 0x5a;

    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(
        talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
        TALOS_RT_OK);
    void *frame = nullptr;
    uint64_t frameSize = 0;
    ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
              TALOS_RT_OK);
    ASSERT_EQ(frameSize, 64u);
    std::array<uint64_t, 3> reference{
        0, talos_rt_v1_native_state_static_handle(1), 0};
    std::memcpy(frame, reference.data(), sizeof(reference));
    std::array<uint64_t, 4> planes{testCase.put, 0, 0, 0};
    std::memcpy(static_cast<uint8_t *>(frame) + 32, planes.data(),
                sizeof(planes));
    struct {
      talos_rt_wait_record_v1 wait;
      talos_rt_wait_entry_v1 entry;
    } waitRecord{{TALOS_RT_VERSION, TALOS_RT_SUSPEND_EDGE, 0, 1, 0, 0},
                 {reference[1], TALOS_RT_WAIT_EDGE_CHANGE, 65}};
    std::vector<std::unique_ptr<SignalSubscription>> subscriptions;
    std::unique_ptr<SignalWaitLatch> latch;
    ASSERT_TRUE(talos_rt_register_signal_wait_unlocked(
        context, &waitRecord.wait, subscriptions, latch));
    ASSERT_TRUE(latch);
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_v1_process_instance_execute(
                  instance, context, TALOS_RT_TIER_BYTECODE, &action),
              TALOS_RT_OK);
    if (testCase.store) {
      EXPECT_EQ(value[0], testCase.put);
      EXPECT_EQ(latch->triggered, testCase.wakes);
    } else {
      std::memcpy(planes.data(), static_cast<uint8_t *>(frame) + 32,
                  sizeof(planes));
      EXPECT_EQ(planes[0], 0x5au);
      EXPECT_EQ(planes[2], 0u);
    }
    talos_rt_unregister_signal_wait_unlocked(context, subscriptions);
    EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
    context->nativeScheduleRunning = false;
    context->nativeSchedulePlan = nullptr;
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, SpawnRetainsStableAutomaticHandlesAndReclaimsTaskState) {
  std::vector<uint8_t> bytecode = makeAutomaticSpawnBytecode();
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             65,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  std::array<uint32_t, 1> continuations{{0}};
  talos_rt_frame_layout_v1 layout{TALOS_RT_VERSION,     0, 8, 8, nullptr, 0, 1,
                                  continuations.data(), 0};
  layout.checksum = frameChecksum(layout);
  talos_rt_process_descriptor_v1 descriptor{
      {TALOS_RT_DESCRIPTOR_PROCESS, 0, 71},
      TALOS_RT_VERSION,
      0,
      TALOS_RT_TIER_MASK_BYTECODE,
      0,
      &layout,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      &execution,
      &entry};

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  std::array<uint8_t, 9> initial{}, dummy{};
  uint64_t automatic = UINT64_MAX;
  ASSERT_EQ(talos_rt_v1_native_state_alloc(context, 65, initial.data(),
                                           initial.data(), &automatic),
            TALOS_RT_OK);
  // The canonical process capture owns the extra reference that its native
  // spawn helper would normally establish.
  ASSERT_EQ(talos_rt_v1_native_state_retain(context, automatic), TALOS_RT_OK);

  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&descriptor, &instance),
            TALOS_RT_OK);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
            TALOS_RT_OK);
  ASSERT_EQ(frameSize, 8u);
  std::memcpy(frame, &automatic, sizeof(automatic));
  ASSERT_EQ(talos_rt_v1_scheduler_add(context, instance, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_TRUE(context->scheduledProcesses.empty());
  EXPECT_TRUE(context->scheduledDesignTasks.empty());
  EXPECT_TRUE(context->logicalProcessParentsWithChildren.empty());
  EXPECT_EQ(context->terminatedDesignTasks.rangeCount(), 1u);
  EXPECT_EQ(context->designTaskFrames.size(), 1u);
  std::array<uint8_t, 9> value{}, unknown{};
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(
                context, dummy.data(), 65, automatic, 65, 0, 0, value.data()),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(
                context, dummy.data(), 65, automatic, 65, 1, 0, unknown.data()),
            TALOS_RT_OK);
  EXPECT_EQ(value[0], 0xf0);
  EXPECT_EQ(value[7], 0x12);
  EXPECT_EQ(value[8], 1u);
  EXPECT_EQ(unknown[0], 0x30);

  // Allocation IDs are monotonic. ID two was allocated by the child task and
  // must have lost its owner reference when that task terminated.
  uint64_t taskOwned = (UINT64_C(1) << 63) | (UINT64_C(2) << 32);
  EXPECT_EQ(talos_rt_v1_native_state_load_plane(
                context, dummy.data(), 65, taskOwned, 65, 0, 0, value.data()),
            TALOS_RT_INVALID_HANDLE);
  ASSERT_EQ(talos_rt_v1_native_state_release(context, automatic, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_native_state_load_plane(
                context, dummy.data(), 65, automatic, 65, 0, 0, value.data()),
            TALOS_RT_INVALID_HANDLE);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, SpawnRoundTripsReservedPreponedEventHandle) {
  std::vector<uint8_t> bytecode = makePreponedEventSpawnBytecode();
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             0,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  std::array<uint32_t, 1> continuations{{0}};
  talos_rt_frame_layout_v1 layout{TALOS_RT_VERSION,     0, 8, 8, nullptr, 0, 1,
                                  continuations.data(), 0};
  layout.checksum = frameChecksum(layout);
  talos_rt_process_descriptor_v1 descriptor{
      {TALOS_RT_DESCRIPTOR_PROCESS, 0, 72},
      TALOS_RT_VERSION,
      0,
      TALOS_RT_TIER_MASK_BYTECODE,
      0,
      &layout,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      &execution,
      &entry};

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&descriptor, &instance),
            TALOS_RT_OK);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(instance, &frame, &frameSize),
            TALOS_RT_OK);
  ASSERT_GE(frameSize, sizeof(uint64_t));
  uint64_t preponed = TALOS_RT_STABLE_HANDLE_PREPONED_EVENT;
  std::memcpy(frame, &preponed, sizeof(preponed));

  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  EXPECT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ScheduledSignalWaitUsesDirectSubscriptions) {
  std::vector<uint8_t> bytecode = makeSignalWaitSpawnBytecode();
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             65,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  std::array<uint32_t, 1> continuations{{0}};
  talos_rt_frame_layout_v1 layout{TALOS_RT_VERSION,     0, 8, 8, nullptr, 0, 1,
                                  continuations.data(), 0};
  layout.checksum = frameChecksum(layout);
  talos_rt_process_descriptor_v1 descriptor{
      {TALOS_RT_DESCRIPTOR_PROCESS, 0, 72},
      TALOS_RT_VERSION,
      0,
      TALOS_RT_TIER_MASK_BYTECODE,
      0,
      &layout,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      &execution,
      &entry};

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  context->signalDiagnosticsEnabled = true;
  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&descriptor, &instance),
            TALOS_RT_OK);
  uint64_t capturedHandle = 16;
  std::memcpy(instance->frame, &capturedHandle, sizeof(capturedHandle));
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  ASSERT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  ASSERT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);

  ASSERT_EQ(context->scheduledDesignTasks.size(), 1u);
  ScheduledDesignTask &task = context->scheduledDesignTasks.front();
  ASSERT_LE(8 + sizeof(talos_rt_wait_record_v1) +
                sizeof(talos_rt_wait_entry_v1),
            task.scratchOffset);
  auto *wait =
      reinterpret_cast<talos_rt_wait_record_v1 *>(task.frame.data() + 8);
  auto *waitEntry = reinterpret_cast<talos_rt_wait_entry_v1 *>(wait + 1);
  *wait = {TALOS_RT_VERSION, TALOS_RT_SUSPEND_EDGE, 0, 1, 0, 0};
  *waitEntry = {16, TALOS_RT_WAIT_EDGE_NEGEDGE, 8};

  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  ASSERT_EQ(context->scheduledDesignTasks.size(), 1u);
  ASSERT_EQ(context->scheduledDesignTasks.front().signalSubscriptions.size(),
            1u);
  talos_rt_v1_scheduler_signal(
      context, 18, 1, TALOS_RT_SIGNAL_CHANGE | TALOS_RT_SIGNAL_POSEDGE);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(context->scheduledDesignTasks.size(), 1u);
  EXPECT_EQ(context->scheduledDesignTasks.front().signalSubscriptions.size(),
            1u);
  talos_rt_v1_scheduler_signal(
      context, 18, 1, TALOS_RT_SIGNAL_CHANGE | TALOS_RT_SIGNAL_NEGEDGE);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(context->scheduledDesignTasks.size(), 1u);
  EXPECT_EQ(context->scheduledDesignTasks.front().signalSubscriptions.size(),
            1u);
  EXPECT_EQ(context->signalDiagnostics.subscriptionsHighWater, 1u);
  talos_rt_v1_scheduler_signal(
      context, 18, 1, TALOS_RT_SIGNAL_CHANGE | TALOS_RT_SIGNAL_NEGEDGE);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_TRUE(context->scheduledDesignTasks.empty());
  EXPECT_TRUE(context->signalSubscriptionBuckets.empty());
  EXPECT_EQ(context->signalDiagnostics.subscriptionsHighWater, 1u);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode,
     ScheduledEventOnlyComputedWaitUnregistersAndRejectsPeriodicAOT) {
  std::vector<uint8_t> bytecode = makeEventOnlyComputedWaitBytecode();
  talos_rt_observer_descriptor_v1 observer{
      designEventOnlyObserverID, nullptr, 0, 1, 0, 0, nullptr, 0};
  talos_rt_execution_descriptor_v1 execution{};
  execution.version = TALOS_RT_VERSION;
  execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
  execution.bytecode = bytecode.data();
  execution.bytecode_size = bytecode.size();
  execution.checksum = imageChecksum(bytecode);
  execution.observers = &observer;
  execution.observer_count = 1;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);

  ScheduledDesignTask task;
  task.id = 0x7d03;
  task.function = 1;
  task.frame.resize(sizeof(DesignEventOnlyComputedWait) + 8);
  task.scratchOffset = sizeof(DesignEventOnlyComputedWait);
  task.scratchSize = 8;
  task.urgent = true;
  task.homeRegion = TALOS_RT_REGION_ACTIVE;
  task.queuedRegion = TALOS_RT_REGION_ACTIVE;
  task.insertionSequence = context->nextSchedulerSequence++;
  auto &record =
      *reinterpret_cast<DesignEventOnlyComputedWait *>(task.frame.data());
  record = {};
  record.wait = {TALOS_RT_VERSION,
                 TALOS_RT_SUSPEND_OBSERVER,
                 TALOS_RT_COMPUTED_WAIT_INTERLEAVED,
                 1,
                 1,
                 0,
                 1,
                 1,
                 offsetof(DesignEventOnlyComputedWait, observer),
                 offsetof(DesignEventOnlyComputedWait, dependency),
                 offsetof(DesignEventOnlyComputedWait, dependency),
                 offsetof(DesignEventOnlyComputedWait, clause),
                 offsetof(DesignEventOnlyComputedWait, previousValue),
                 0,
                 sizeof(DesignEventOnlyComputedWait),
                 0};
  record.observer = {designEventOnlyObserverID,
                     0,
                     0,
                     0,
                     1,
                     static_cast<uint32_t>(
                         offsetof(DesignEventOnlyComputedWait, previousValue)),
                     0};
  // Generic computed waits may be driven only by an event, so lifecycle
  // accounting cannot rely on a signal subscription being present.
  record.dependency = {designEventOnlyDependencyID,
                       TALOS_RT_OBSERVER_DEPENDENCY_EVENT, 1};
  record.clause = {0, TALOS_RT_OBSERVER_CONDITION_NONE,
                   TALOS_RT_WAIT_EDGE_POSEDGE,
                   TALOS_RT_COMPUTED_CLAUSE_EVENT_PRIMARY};
  context->scheduledDesignTaskIndices.emplace(task.id, 0);
  context->designPollCandidates.insert(task.id);
  context->scheduledDesignTasks.push_back(std::move(task));

  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  ASSERT_EQ(context->scheduledDesignTasks.size(), 1u);
  EXPECT_TRUE(
      context->scheduledDesignTasks.front().signalSubscriptions.empty());
  EXPECT_TRUE(
      context->scheduledDesignTasks.front().computedObserverWaitRegistered);
  EXPECT_EQ(context->scheduledDesignTasks.front().continuation, 1u);
  EXPECT_EQ(context->activeComputedObserverWaiterCount, 1u);
  // This is the exact cold predicate used by periodic AOT preparation; unlike
  // the ordinary specialization predicate it deliberately permits the
  // scheduled design task itself and rejects its live computed waiter.
  EXPECT_FALSE(nativePeriodicAOTEnvironmentClean(context));

  talos_rt_v1_scheduler_event(context, designEventOnlyDependencyID, 0);
  EXPECT_TRUE(context->scheduledDesignTasks.front().signalTriggered);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_TRUE(context->scheduledDesignTasks.empty());
  EXPECT_EQ(context->activeComputedObserverWaiterCount, 0u);
  EXPECT_TRUE(nativePeriodicAOTEnvironmentClean(context));
  talos_rt_v1_context_destroy(context);
}

void addBlockedForeverDesignTasks(talos_rt_context *context,
                                  uint64_t slowCount) {
  context->scheduledDesignTasks.reserve(context->scheduledDesignTasks.size() +
                                        slowCount);
  context->scheduledDesignTaskIndices.reserve(
      context->scheduledDesignTaskIndices.size() + slowCount);
  context->designPollCandidates.reserve(context->designPollCandidates.size() +
                                        slowCount);
  for (uint64_t index = 0; index != slowCount; ++index) {
    ScheduledDesignTask slow;
    do {
      slow.id = context->nextDesignTaskID++;
    } while (context->scheduledDesignTaskIndices.count(slow.id));
    slow.function = 0;
    slow.frame.resize(64);
    slow.scratchOffset = 32;
    slow.scratchSize = 32;
    slow.started = true;
    slow.suspendKind = TALOS_RT_SUSPEND_FOREVER;
    context->scheduledDesignTaskIndices.emplace(
        slow.id, context->scheduledDesignTasks.size());
    context->designPollCandidates.insert(slow.id);
    context->scheduledDesignTasks.push_back(std::move(slow));
  }
}

void expectLargeDirectSignalCohortScansLinearly(uint64_t cohortSize,
                                                uint64_t slowCount = 0) {
  std::vector<uint8_t> bytecode = makeSignalWaitSpawnBytecode();
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             65,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  std::array<uint32_t, 1> continuations{{0}};
  talos_rt_frame_layout_v1 layout{TALOS_RT_VERSION,     0, 8, 8, nullptr, 0, 1,
                                  continuations.data(), 0};
  layout.checksum = frameChecksum(layout);
  talos_rt_process_descriptor_v1 descriptor{
      {TALOS_RT_DESCRIPTOR_PROCESS, 0, 72},
      TALOS_RT_VERSION,
      0,
      TALOS_RT_TIER_MASK_BYTECODE,
      0,
      &layout,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      &execution,
      &entry};

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  for (uint64_t index = 0; index != cohortSize; ++index) {
    talos_rt_process_instance_v1 *instance = nullptr;
    ASSERT_EQ(talos_rt_v1_process_instance_create(&descriptor, &instance),
              TALOS_RT_OK);
    uint64_t capturedHandle = 16;
    std::memcpy(instance->frame, &capturedHandle, sizeof(capturedHandle));
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_v1_process_instance_execute(
                  instance, context, TALOS_RT_TIER_BYTECODE, &action),
              TALOS_RT_OK);
    ASSERT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
    ASSERT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  }

  ASSERT_EQ(context->scheduledDesignTasks.size(), cohortSize);
  for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
    ASSERT_LE(8 + sizeof(talos_rt_wait_record_v1) +
                  sizeof(talos_rt_wait_entry_v1),
              task.scratchOffset);
    auto *wait =
        reinterpret_cast<talos_rt_wait_record_v1 *>(task.frame.data() + 8);
    auto *waitEntry = reinterpret_cast<talos_rt_wait_entry_v1 *>(wait + 1);
    *wait = {TALOS_RT_VERSION, TALOS_RT_SUSPEND_EDGE, 0, 1, 0, 0};
    *waitEntry = {16, TALOS_RT_WAIT_EDGE_NEGEDGE, 8};
  }
  // Start every child and establish its first direct signal subscription.
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  ASSERT_EQ(context->scheduledDesignTasks.size(), cohortSize);
  ASSERT_TRUE(context->designPollCandidates.empty());

  addBlockedForeverDesignTasks(context, slowCount);

  context->signalDiagnosticsEnabled = true;
  context->signalDiagnostics.candidateScans = 0;
  context->signalDiagnostics.readinessCalls = 0;
  // Wave one resumes every task, which then suspends on the same direct wait.
  talos_rt_v1_scheduler_signal(
      context, 18, 1, TALOS_RT_SIGNAL_CHANGE | TALOS_RT_SIGNAL_NEGEDGE);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  ASSERT_EQ(context->scheduledDesignTasks.size(), cohortSize + slowCount);
  ASSERT_EQ(context->designPollCandidates.size(), slowCount);
  EXPECT_EQ(context->signalDiagnostics.candidateScans,
            slowCount * (cohortSize + 1) + 2 * cohortSize - 1);

  // A second independent wave proves the resuspended tasks stay out of the
  // poll set until their next trigger. This continuation terminates them.
  talos_rt_v1_scheduler_signal(
      context, 18, 1, TALOS_RT_SIGNAL_CHANGE | TALOS_RT_SIGNAL_NEGEDGE);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(context->scheduledDesignTasks.size(), slowCount);
  EXPECT_EQ(context->designPollCandidates.size(), slowCount);
  // Each wave performs one exact cohort build plus N-1 cached validations;
  // every cached validation still examines all slow candidates exactly.
  // The former behavior performed N + (N-1) + ... + 1 scans per wave.
  EXPECT_EQ(context->signalDiagnostics.candidateScans,
            2 * (slowCount * (cohortSize + 1) + 2 * cohortSize - 1));
  EXPECT_EQ(context->signalDiagnostics.readinessCalls,
            2 * (2 * cohortSize - 1));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, DirectSignalCohort256ScansLinearly) {
  expectLargeDirectSignalCohortScansLinearly(256);
}

TEST(DesignBytecode, DirectSignalCohort1024ScansLinearly) {
  expectLargeDirectSignalCohortScansLinearly(1024);
}

TEST(DesignBytecode, DirectSignalCohortRescansOneSlowCandidate) {
  expectLargeDirectSignalCohortScansLinearly(256, 1);
}

TEST(DesignBytecode, DirectSignalCohortRescansEightSlowCandidates) {
  expectLargeDirectSignalCohortScansLinearly(256, 8);
}

TEST(DesignBytecode, DirectSignalCohortRescans64SlowCandidates) {
  expectLargeDirectSignalCohortScansLinearly(256, 64);
}

void addReadyTerminatingDesignTasks(talos_rt_context *context, uint64_t count,
                                    uint32_t region) {
  context->scheduledDesignTasks.reserve(context->scheduledDesignTasks.size() +
                                        count);
  context->scheduledDesignTaskIndices.reserve(
      context->scheduledDesignTaskIndices.size() + count);
  context->designPollCandidates.reserve(context->designPollCandidates.size() +
                                        count);
  for (uint64_t index = 0; index != count; ++index) {
    ScheduledDesignTask task;
    task.id = 100 + index;
    task.function = 0;
    task.frame.resize(64);
    task.scratchOffset = 32;
    task.scratchSize = 32;
    task.started = true;
    task.suspendKind = TALOS_RT_SUSPEND_CHANGE;
    task.signalTriggered = true;
    task.queuedRegion = region;
    task.scheduleRank = 3;
    task.insertionSequence = count - index;
    context->scheduledDesignTaskIndices.emplace(
        task.id, context->scheduledDesignTasks.size());
    context->designPollCandidates.insert(task.id);
    context->scheduledDesignTasks.push_back(std::move(task));
  }
}

// Use the context's own image so these cases exercise its decoded plan.
struct BytecodeRun {
  talos_rt_execution_descriptor_v1 execution{};
  talos_rt_context *context = nullptr;
  size_t prefix = 0;
  std::vector<uint64_t> frame;
  talos_rt_fragment_action_v1 action{};

  talos_rt_status init(std::vector<uint8_t> &bytes, uint64_t bits = 1,
                       size_t callerWords = 0) {
    put64(bytes, 32, imageChecksum(bytes));
    execution.version = TALOS_RT_VERSION;
    execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE;
    execution.bytecode = bytes.data();
    execution.bytecode_size = bytes.size();
    execution.state_bit_count = bits;
    execution.checksum = imageChecksum(bytes);
    prefix = callerWords;
    frame.resize(prefix +
                 get64(bytes, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE + 56) / 8);
    return talos_rt_v1_context_create_for_design(&execution, &context);
  }

  talos_rt_status run(uint64_t limit = 0) {
    return talos_rt_execute_design_bytecode(
        {&execution, 0, 0}, context, frame.data(), frame.size() * 8, prefix * 8,
        (frame.size() - prefix) * 8, 0, limit, &action);
  }

  ~BytecodeRun() {
    if (context)
      talos_rt_v1_context_destroy(context);
  }
};

TEST(DesignBytecode, OverlappingBlockArgumentShiftReadsBothOldSources) {
  auto bytes = makeBlockCopyBytecode();
  size_t operands = get64(bytes, 88);
  // Adjacent destinations r6,r7 receive r5,r6. A forward copy loses r6.
  for (unsigned i = 0; i < 2; ++i) {
    put32(bytes, operands + 8 * i, 6 + i);
    put32(bytes, operands + 8 * i + 4, 5 + i);
  }
  instruction(bytes, get64(bytes, 72), 8, TALOS_RT_DB_JUMP, 0, 0, 0, 2, 0, 0,
              15);
  BytecodeRun vm;
  ASSERT_EQ(vm.init(bytes), TALOS_RT_OK);
  ASSERT_EQ(vm.run(), TALOS_RT_OK);
  for (unsigned i = 0; i < 12; ++i) {
    EXPECT_EQ(vm.frame[20 + i], 0x500u + i);
    EXPECT_EQ(vm.frame[32 + i], 0x600u + i);
  }
}

TEST(DesignBytecode, FinalBranchFallsOffOrConsumesOneStepPerIteration) {
  for (unsigned take : {0u, 1u}) {
    auto bytes = makeFallOffBytecode();
    size_t code = get64(bytes, 72), last = get64(bytes, 80) - 1;
    putLayout(bytes, get64(bytes, 56), 1, 0, TALOS_RT_DBREG_LOGIC, 1, 0, 16);
    put64(bytes, get64(bytes, 104), take);
    instruction(bytes, code, 0, TALOS_RT_DB_JUMP, 0, 0, 0, 0, 0, 0, last - 1);
    instruction(bytes, code, last - 1, TALOS_RT_DB_CONSTANT);
    instruction(bytes, code, last, TALOS_RT_DB_BRANCH, 0, 0, 0, 0, 0, 0,
                last - 1);
    BytecodeRun vm;
    ASSERT_EQ(vm.init(bytes), TALOS_RT_OK);
    EXPECT_EQ(vm.run(2), TALOS_RT_STEP_LIMIT);
    EXPECT_EQ(vm.run(3),
              take ? TALOS_RT_STEP_LIMIT : TALOS_RT_INVALID_BYTECODE);
  }
}

TEST(DesignBytecode, NonzeroFunctionStartAndFinalBackedge) {
  auto bytes = makeMixedPathBytecode();
  size_t fn = get64(bytes, 40), code = get64(bytes, 72);
  put64(bytes, fn + 16, 1);
  put64(bytes, fn + 24, 3);
  put64(bytes, get64(bytes, 120) + 8, 1);
  instruction(bytes, code, 1, TALOS_RT_DB_JUMP, 0, 0, 0, 0, 0, 0, 3);
  instruction(bytes, code, 2, TALOS_RT_DB_TERMINATE);
  instruction(bytes, code, 3, TALOS_RT_DB_JUMP, 0, 0, 0, 0, 0, 0, 2);
  BytecodeRun vm;
  ASSERT_EQ(vm.init(bytes), TALOS_RT_OK);
  EXPECT_EQ(vm.run(2), TALOS_RT_STEP_LIMIT);
  EXPECT_EQ(vm.run(3), TALOS_RT_OK);
}

TEST(DesignBytecode, WideSignAndEqualityPreserveAmbiguityAndKnownMismatches) {
  // The sign is Z. A known difference farther down still decides equality.
  for (unsigned width : {65u, 128u, 129u}) {
    for (bool mismatch : {false, true}) {
      auto bytes = makeBlockCopyBytecode();
      size_t code = get64(bytes, 72), data = get64(bytes, 104);
      size_t limbs = (width + 63) / 64;
      put64(bytes, data, 0x80000001);
      put64(bytes, data + 8, 0x80000000);
      put64(bytes, data + 16, 0x80000000 | unsigned(!mismatch));
      put64(bytes, data + 24, 0x80000000);
      for (unsigned i = 0; i < 2; i++) {
        putLayout(bytes, get64(bytes, 56), 9, 5 + i, TALOS_RT_DBREG_LOGIC,
                  width, 64 + 96 * i, 16 * limbs);
        instruction(bytes, code, 2 + i, TALOS_RT_DB_EXTRACT,
                    TALOS_RT_DB_EXTRACT_SIGN_EXTEND, 5 + i, i, UINT32_MAX);
      }
      instruction(bytes, code, 4, TALOS_RT_DB_COMPARE, TALOS_RT_DB_CMP_NE, 8, 5,
                  6);
      instruction(bytes, code, 5, TALOS_RT_DB_COMPARE, TALOS_RT_DB_CMP_EQ, 2, 5,
                  6);
      instruction(bytes, code, 6, TALOS_RT_DB_TERMINATE);
      put64(bytes, get64(bytes, 40) + 24, 7);
      BytecodeRun vm;
      ASSERT_EQ(vm.init(bytes), TALOS_RT_OK);
      ASSERT_EQ(vm.run(), TALOS_RT_OK);
      uint64_t tail = width == 128 ? UINT64_MAX : 1;
      EXPECT_EQ(vm.frame[8 + limbs - 1], tail);
      EXPECT_EQ(vm.frame[8 + 2 * limbs - 1], tail);
      EXPECT_EQ(vm.frame[44], unsigned(mismatch));
      EXPECT_EQ(vm.frame[45], unsigned(!mismatch));
      EXPECT_EQ(vm.frame[4], 0u);
    }
  }
}

TEST(DesignBytecode, DivisionHandlesNegativeLimitsAndHighDivisorLimbs) {
  using namespace talos::designbytecode;
  Logic minimum{64, true, {uint64_t{1} << 63}, {0}};
  Logic minusOne{64, true, {UINT64_MAX}, {0}};
  auto [q, r] = divide(minimum, minusOne, true);
  EXPECT_EQ(q.value[0], minimum.value[0]);
  EXPECT_EQ(r.value[0], 0u);
  Logic minusSeven{4, true, {9}, {0}}, three{4, true, {3}, {0}};
  auto result = divide(minusSeven, three, true);
  EXPECT_EQ(result.first.value[0], 14u);
  EXPECT_EQ(result.second.value[0], 15u);
  for (unsigned unknown : {0u, 1u}) {
    Logic divisor{4, true, {unknown}, {unknown}};
    auto invalid = divide(minusSeven, divisor, false);
    EXPECT_EQ(invalid.first.unknown[0], 15u);
    EXPECT_EQ(invalid.second.unknown[0], 15u);
  }
  Logic wide{65, true, {3, 1}, {0, 0}}, high{65, true, {0, 1}, {0, 0}};
  auto multi = divide(wide, high, false);
  EXPECT_EQ(multi.first.value[0], 1u);
  EXPECT_EQ(multi.second.value[0], 3u);
}

// The caller provides a handle followed by a signed index and its X/Z mask.
// Return the stored slice and the change flag in the same caller frame.
std::vector<uint8_t> makeSliceStore(unsigned width, bool continuous = false) {
  auto bytes = makeVPIBytecode();
  size_t code = get64(bytes, 72), data = get64(bytes, 104),
         layouts = get64(bytes, 56);
  putLayout(bytes, layouts, 10, 0, TALOS_RT_DBREG_BITS, 1, 0, 8);
  putLayout(bytes, layouts, 10, 4, TALOS_RT_DBREG_LOGIC, 64, 32, 16);
  size_t size = width > 64 ? 32 : 16;
  putLayout(bytes, layouts, 10, 6, TALOS_RT_DBREG_LOGIC, width, 72, size);
  putLayout(bytes, layouts, 10, 9, TALOS_RT_DBREG_LOGIC, width, 144, size);
  instruction(bytes, code, 0, TALOS_RT_DB_LOAD_FRAME,
              TALOS_RT_DESCRIPTOR_STORAGE, 8, 0, 0, 0, 128);
  instruction(bytes, code, 1, TALOS_RT_DB_LOAD_FRAME, 0, 4, 0, 0, 0, 0, 8);
  instruction(bytes, code, 2, TALOS_RT_DB_HANDLE_OFFSET, 0, 8, 8, 4, 0, width);
  instruction(bytes, code, 3, TALOS_RT_DB_CONSTANT, 0, 6);
  instruction(bytes, code, 4, TALOS_RT_DB_STORE_STATE,
              TALOS_RT_DB_STORE_STATE_CHANGED |
                  (continuous ? TALOS_RT_DB_STORE_STATE_CONTINUOUS : 0),
              0, 8, 6);
  instruction(bytes, code, 5, TALOS_RT_DB_LOAD_STATE, 0, 9, 8);
  instruction(bytes, code, 6, TALOS_RT_DB_STORE_FRAME, 0, 0, 9);
  instruction(bytes, code, 7, TALOS_RT_DB_STORE_FRAME, 0, 0, 0, 0, 0, 0, 32);
  instruction(bytes, code, 8, TALOS_RT_DB_TERMINATE);
  put64(bytes, get64(bytes, 40) + 24, 9);
  put64(bytes, data, 0xa5);
  put64(bytes, data + 8, width > 64 ? 1 : 4);
  put64(bytes, data + 16, 0);
  put64(bytes, data + 24, 0);
  return bytes;
}

TEST(DesignBytecode, AutomaticSliceAtLastBitAndBeyond) {
  auto bytes = makeSliceStore(65);
  BytecodeRun vm;
  ASSERT_EQ(vm.init(bytes, 128, 5), TALOS_RT_OK);
  for (bool plane : {false, true}) {
    std::array<uint8_t, 16> init{};
    uint64_t root = 0;
    ASSERT_EQ(talos_rt_v1_native_state_alloc(vm.context, 128, init.data(),
                                             plane ? init.data() : nullptr,
                                             &root),
              TALOS_RT_OK);
    // A write at 63 raises the last bit. The clipped write at 64
    // clears it again. Watch both directions on the automatic identity.
    struct {
      talos_rt_wait_record_v1 wait;
      talos_rt_wait_entry_v1 entry;
    } edge{{TALOS_RT_VERSION, TALOS_RT_SUSPEND_EDGE, 0, 1, 0, 0},
           {talos_rt_v1_native_handle_offset(root, 127),
            TALOS_RT_WAIT_EDGE_POSEDGE, 1}};
    std::vector<std::unique_ptr<SignalSubscription>> rising, falling;
    std::unique_ptr<SignalWaitLatch> pos, neg;
    ASSERT_TRUE(talos_rt_register_signal_wait_unlocked(vm.context, &edge.wait,
                                                       rising, pos));
    edge.entry.edge = TALOS_RT_WAIT_EDGE_NEGEDGE;
    ASSERT_TRUE(talos_rt_register_signal_wait_unlocked(vm.context, &edge.wait,
                                                       falling, neg));
    for (auto [offset, mask] : {std::pair<uint64_t, uint64_t>{63, 0},
                                {64, 0},
                                {UINT64_MAX, 0},
                                {0, 1}}) {
      vm.frame[0] = root;
      vm.frame[1] = offset;
      vm.frame[2] = mask;
      ASSERT_EQ(vm.run(), TALOS_RT_OK);
      EXPECT_EQ(vm.frame[0], mask ? 0u : offset == UINT64_MAX ? 0xa4u : 0xa5u);
      EXPECT_EQ(vm.frame[1], offset == 64 || mask ? 0u : 1u);
      EXPECT_EQ(vm.frame[2],
                mask ? UINT64_MAX : uint64_t(offset == UINT64_MAX));
      EXPECT_EQ(vm.frame[3], uint64_t(offset == 64 || mask));
      EXPECT_EQ(vm.frame[4], uint64_t(!mask));
      EXPECT_TRUE(pos->triggered);
      EXPECT_EQ(neg->triggered, offset != 63);
    }
    talos_rt_unregister_signal_wait_unlocked(vm.context, rising);
    talos_rt_unregister_signal_wait_unlocked(vm.context, falling);
    EXPECT_EQ(talos_rt_v1_native_state_release(vm.context, root, 0),
              TALOS_RT_OK);
  }
}

TEST(DesignBytecode, EqualStoreRepairsStaleMirrorWithoutAnotherEdge) {
  auto bytes = makeSliceStore(8, true);
  std::array<uint64_t, 2> v{}, x{};
  BytecodeRun vm;
  ASSERT_EQ(vm.init(bytes, 128, 5), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_sync(
                vm.context, reinterpret_cast<uint8_t *>(v.data()),
                reinterpret_cast<uint8_t *>(x.data()), 128),
            TALOS_RT_OK);
  auto store = [&] {
    vm.frame[0] = 0;
    vm.frame[1] = 60;
    vm.frame[2] = 0;
    ASSERT_EQ(vm.run(), TALOS_RT_OK);
    EXPECT_EQ(vm.frame[0], 0xa5u);
    EXPECT_EQ(vm.frame[1], 4u);
    EXPECT_EQ(v[0], uint64_t{5} << 60);
    EXPECT_EQ(v[1], 10u);
    EXPECT_EQ(x[0], uint64_t{4} << 60);
    EXPECT_EQ(x[1], 0u);
  };
  store();
  EXPECT_EQ(vm.frame[4], 1u);
  uint64_t epoch = vm.context->schedulerEpoch;
  v = {};
  x = {};
  store();
  EXPECT_EQ(vm.frame[4], 0u);
  EXPECT_EQ(vm.context->schedulerEpoch, epoch);
  EXPECT_EQ(vm.context->continuousMask[0], uint64_t{15} << 60);
  EXPECT_EQ(vm.context->continuousMask[1], 15u);
  EXPECT_EQ(vm.context->continuousUnknown[0], uint64_t{4} << 60);
}

TEST(DesignBytecode, SleepingEdgeCannotWinUntilLatched) {
  for (unsigned count : {3u, 19u}) {
    Fixture fixture;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    addReadyTerminatingDesignTasks(context, count, TALOS_RT_REGION_ACTIVE);
    auto &waiter = context->scheduledDesignTasks.front();
    waiter.signalTriggered = false;
    waiter.suspendKind = TALOS_RT_SUSPEND_EDGE;
    waiter.scheduleRank = 0;
    waiter.signalLatch = std::make_unique<SignalWaitLatch>();
    bool progress = false;
    ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                           UINT64_MAX, &progress),
              TALOS_RT_OK);
    ASSERT_TRUE(progress);
    EXPECT_EQ(context->terminatedDesignTasks.count(99 + count), 1u);
    auto pos = context->scheduledDesignTaskIndices.find(100);
    ASSERT_NE(pos, context->scheduledDesignTaskIndices.end());
    context->scheduledDesignTasks[pos->second].signalLatch->triggered = true;
    ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                           UINT64_MAX, &progress),
              TALOS_RT_OK);
    EXPECT_EQ(context->terminatedDesignTasks.count(100), 1u);
    talos_rt_v1_context_destroy(context);
  }
}

class BytecodeDepositTest : public BoundaryDepositTest {
protected:
  void SetUp() override {
    auto &b = fixture.bytecode;
    b = makeSchedulerBytecode();
    auto code = get64(b, 72);
    // A bytecode process samples the old low byte, writes its input and
    // samples the result. The high bit belongs to the VPI client.
    putLayout(b, get64(b, 56), 4, 2, TALOS_RT_DBREG_BITS, 8, 48, 8);
    instruction(b, code, 0, TALOS_RT_DB_MAKE_HANDLE, 0, 1,
                TALOS_RT_DESCRIPTOR_STORAGE, 65);
    instruction(b, code, 1, TALOS_RT_DB_LOAD_STATE, 0, 0, 1);
    instruction(b, code, 2, TALOS_RT_DB_LOAD_FRAME, 0, 2);
    instruction(b, code, 3, TALOS_RT_DB_STORE_STATE, 0, 0, 1, 2);
    instruction(b, code, 4, TALOS_RT_DB_LOAD_STATE, 0, 2, 1);
    instruction(b, code, 5, TALOS_RT_DB_TERMINATE);
    put64(b, get64(b, 40) + 24, 6);
    put64(b, 32, imageChecksum(b));
    fixture.execution.bytecode = b.data();
    fixture.execution.bytecode_size = b.size();
    fixture.execution.checksum = imageChecksum(b);
    BoundaryDepositTest::SetUp();
  }

  void store(unsigned input, unsigned before, unsigned after) {
    std::array<uint64_t, 12> frame{input};
    talos_rt_fragment_action_v1 action{};
    ASSERT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                               frame.data(), sizeof(frame), 8,
                                               88, 0, 6, &action),
              TALOS_RT_OK);
    EXPECT_EQ(frame[1], before);
    EXPECT_EQ(frame[7], after);
    EXPECT_EQ(read(), int(after));
    EXPECT_EQ(value[0], after);
    EXPECT_EQ(value[1], 1u);
  }
};
INSTANTIATE_TEST_SUITE_P(PlaneModes, BytecodeDepositTest, testing::Bool());

TEST_P(BytecodeDepositTest, SharedPutWatchAndForcedBytecodeStore) {
  timer([&] { put(vpiNoDelay); });
  ASSERT_TRUE(context->stateValue.shared());
  store(5, 7, 5);
  store(7, 5, 7);
  ASSERT_TRUE(context->stateValue.shared());
  timer([&] {
    watch();
    put(vpiNoDelay);
  });
  EXPECT_TRUE(changes.empty());
  EXPECT_FALSE(context->stateValue.shared());
  store(9, 7, 9);
  store(9, 9, 9);
  EXPECT_EQ(changes, std::vector<int>({9}));
  timer([&] { put(vpiForceFlag); });
  store(11, 7, 7);
  timer([&] { EXPECT_EQ(release(), 7); });
  store(11, 7, 11);
  EXPECT_EQ(changes, std::vector<int>({9, 7, 11}));
}

TEST(DesignBytecode, SmallDirectSignalSetDoesNotAllocateCohort) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 16, TALOS_RT_REGION_ACTIVE);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_TRUE(context->scheduledDesignTasks.empty());
  EXPECT_EQ(context->designReadyCohort, nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ClockOccurrenceCacheSeparatesOrdinaryFromSlotFinalWaits) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 19, TALOS_RT_REGION_OBSERVED);

  for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
    task.suspendKind = TALOS_RT_SUSPEND_EDGE;
    task.waitOffset = 0;
    task.waitSize =
        sizeof(talos_rt_wait_record_v1) + sizeof(talos_rt_wait_entry_v1);
    auto *wait = reinterpret_cast<talos_rt_wait_record_v1 *>(task.frame.data() +
                                                             task.waitOffset);
    auto *entry = reinterpret_cast<talos_rt_wait_entry_v1 *>(wait + 1);
    *wait = {TALOS_RT_VERSION,
             TALOS_RT_SUSPEND_EDGE,
             TALOS_RT_WAIT_CLOCK_OCCURRENCE,
             1,
             91,
             0};
    *entry = {16, TALOS_RT_WAIT_EDGE_POSEDGE, 1};
  }
  ScheduledDesignTask &slotFinal = context->scheduledDesignTasks.front();
  uint64_t slotFinalID = slotFinal.id;
  auto *slotFinalWait = reinterpret_cast<talos_rt_wait_record_v1 *>(
      slotFinal.frame.data() + slotFinal.waitOffset);
  slotFinalWait->flags |= TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL;

  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_NE(context->designReadyCohort, nullptr);
  ASSERT_TRUE(context->designReadyCohort->valid);
  EXPECT_EQ(context->designReadyCohort->ready.size(), 17u);
  ASSERT_EQ(context->designReadyCohort->slowCandidates.size(), 1u);
  EXPECT_EQ(context->designReadyCohort->slowCandidates.front(), slotFinalID);
  for (const DesignReadyCohortEntry &ready :
       context->designReadyCohort->ready) {
    auto indexed = context->scheduledDesignTaskIndices.find(ready.id);
    ASSERT_NE(indexed, context->scheduledDesignTaskIndices.end());
    const ScheduledDesignTask &task =
        context->scheduledDesignTasks[indexed->second];
    const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
        task.frame.data() + task.waitOffset);
    EXPECT_EQ(wait->flags, TALOS_RT_WAIT_CLOCK_OCCURRENCE);
  }
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, SlowDominantDirectSignalSetStaysOnExactScan) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  constexpr uint64_t readyCount = 17;
  constexpr uint64_t slowCount = 1024;
  addReadyTerminatingDesignTasks(context, readyCount, TALOS_RT_REGION_ACTIVE);
  addBlockedForeverDesignTasks(context, slowCount);
  context->signalDiagnosticsEnabled = true;
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(context->scheduledDesignTasks.size(), slowCount);
  EXPECT_EQ(context->signalDiagnostics.candidateScans,
            readyCount * (readyCount + 1) / 2 + slowCount * (readyCount + 1));
  EXPECT_EQ(context->signalDiagnostics.readinessCalls,
            readyCount * (readyCount + 1) / 2);
  ASSERT_NE(context->designReadyCohort, nullptr);
  EXPECT_FALSE(context->designReadyCohort->valid);
  EXPECT_TRUE(context->designReadyCohort->suppressed);
  EXPECT_TRUE(context->designReadyCohort->persistentSuppression);
  EXPECT_TRUE(context->designReadyCohortExactScan);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode,
     SlowDominantSuppressionSurvivesTransientSchedulerGenerations) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 17, TALOS_RT_REGION_ACTIVE);
  addBlockedForeverDesignTasks(context, 1024);

  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_TRUE(context->designReadyCohort->suppressed);
  EXPECT_EQ(context->designReadyCohort->suppressedCandidateHighWater, 1041u);
  EXPECT_TRUE(context->designReadyCohortExactScan);
  uint64_t rejectedGeneration = context->designReadyCohort->selectionGeneration;

  // Signal publication, time advance, and phase changes affect readiness but
  // cannot affect exact-scan semantics. Keep the negative admission result
  // while the transient poll set only shrinks.
  ++context->schedulerSelectionGeneration;
  ++context->schedulerTime;
  context->schedulerRunningFinals = true;
  progress = true;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  EXPECT_FALSE(progress);
  EXPECT_TRUE(context->designReadyCohort->suppressed);
  EXPECT_EQ(context->designReadyCohort->selectionGeneration,
            rejectedGeneration);

  context->schedulerRunningFinals = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  EXPECT_TRUE(context->designReadyCohort->suppressed);
  EXPECT_EQ(context->designReadyCohort->selectionGeneration,
            rejectedGeneration);

  // Process creation is structural and makes the next call re-probe.
  addBlockedForeverDesignTasks(context, 1);
  talos_rt_invalidate_design_ready_cohort(context);
  uint64_t newNextTaskID = context->nextDesignTaskID;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  EXPECT_TRUE(context->designReadyCohort->suppressed);
  EXPECT_EQ(context->designReadyCohort->nextDesignTaskID, newNextTaskID);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, DesignTaskFilterTransitionsInvalidateCohortState) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 17, TALOS_RT_REGION_ACTIVE);
  addBlockedForeverDesignTasks(context, 1024);

  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_TRUE(context->designReadyCohort->suppressed);
  ASSERT_TRUE(context->designReadyCohort->persistentSuppression);

  uint64_t forcedTask = context->scheduledDesignTasks.front().id;
  talos_rt_set_design_task_filter_unlocked(context, true, forcedTask);
  EXPECT_TRUE(context->nativeScheduleDesignTaskFilterActive);
  EXPECT_FALSE(context->designReadyCohort->valid);
  EXPECT_FALSE(context->designReadyCohort->suppressed);

  // Model state produced while a nested filtered handoff is active. Exiting
  // the filter must discard it rather than reviving the old negative result.
  context->designReadyCohort->suppressed = true;
  context->designReadyCohort->persistentSuppression = true;
  talos_rt_set_design_task_filter_unlocked(context, false, 0);
  EXPECT_FALSE(context->nativeScheduleDesignTaskFilterActive);
  EXPECT_FALSE(context->designReadyCohort->valid);
  EXPECT_FALSE(context->designReadyCohort->suppressed);
  EXPECT_FALSE(context->designReadyCohort->persistentSuppression);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, AllocatedCohortSuppressesAfterSlowDominantShrink) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 17, TALOS_RT_REGION_ACTIVE);
  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_NE(context->designReadyCohort, nullptr);
  ASSERT_TRUE(context->designReadyCohort->valid);
  ASSERT_EQ(context->designReadyCohort->ready.size(), 16u);

  constexpr uint64_t readyCount = 16;
  constexpr uint64_t slowCount = 1024;
  addBlockedForeverDesignTasks(context, slowCount);
  context->signalDiagnosticsEnabled = true;
  context->signalDiagnostics.candidateScans = 0;
  context->signalDiagnostics.readinessCalls = 0;
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(context->scheduledDesignTasks.size(), slowCount);
  EXPECT_EQ(context->signalDiagnostics.candidateScans,
            readyCount * (readyCount + 1) / 2 + slowCount * (readyCount + 1));
  EXPECT_EQ(context->signalDiagnostics.readinessCalls,
            readyCount * (readyCount + 1) / 2);
  EXPECT_FALSE(context->designReadyCohort->valid);
  EXPECT_TRUE(context->designReadyCohort->suppressed);
  EXPECT_TRUE(context->designReadyCohort->persistentSuppression);
  EXPECT_TRUE(context->designReadyCohortExactScan);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, CachedSlowMembershipFallbackCountsAllValidationWork) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 17, TALOS_RT_REGION_ACTIVE);
  addBlockedForeverDesignTasks(context, 1);

  ScheduledDesignTask replacement;
  do {
    replacement.id = context->nextDesignTaskID++;
  } while (context->scheduledDesignTaskIndices.count(replacement.id));
  replacement.function = 0;
  replacement.frame.resize(64);
  replacement.scratchOffset = 32;
  replacement.scratchSize = 32;
  replacement.started = true;
  replacement.terminated = true;
  replacement.suspendKind = TALOS_RT_SUSPEND_FOREVER;
  uint64_t replacementID = replacement.id;
  context->scheduledDesignTaskIndices.emplace(
      replacement.id, context->scheduledDesignTasks.size());
  context->scheduledDesignTasks.push_back(std::move(replacement));

  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_TRUE(context->designReadyCohort->valid);
  ASSERT_EQ(context->designReadyCohort->slowCandidates.size(), 1u);
  uint64_t staleSlow = context->designReadyCohort->slowCandidates.front();
  uint64_t expectedReady = context->designReadyCohort->ready.back().id;
  ASSERT_EQ(context->designPollCandidates.erase(staleSlow), 1u);
  ASSERT_TRUE(context->designPollCandidates.insert(replacementID).second);

  context->signalDiagnosticsEnabled = true;
  context->signalDiagnostics.candidateScans = 0;
  context->signalDiagnostics.readinessCalls = 0;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  EXPECT_EQ(context->terminatedDesignTasks.count(expectedReady), 1u);
  // One cached-head check, one stale slow-membership check, then all 17 live
  // poll members in the safe exact fallback. No validation work is hidden.
  EXPECT_EQ(context->signalDiagnostics.candidateScans, 19u);
  EXPECT_EQ(context->signalDiagnostics.readinessCalls, 17u);
  EXPECT_FALSE(context->designReadyCohort->valid);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, DirectSignalCohortPreservesBoundAndControlOrdering) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  constexpr uint64_t cohortSize = 17;
  addReadyTerminatingDesignTasks(context, cohortSize, TALOS_RT_REGION_ACTIVE);

  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_NE(context->designReadyCohort, nullptr);
  ASSERT_TRUE(context->designReadyCohort->valid);
  // Insertion sequence one belongs to the last inserted task.
  EXPECT_EQ(context->terminatedDesignTasks.count(100 + cohortSize - 1), 1u);

  // The upper bound is strict. Rejecting the cached head must not consume it.
  progress = true;
  ASSERT_EQ(talos_rt_run_one_design_task(context, TALOS_RT_REGION_ACTIVE, 3, 2,
                                         &progress),
            TALOS_RT_OK);
  EXPECT_FALSE(progress);
  ASSERT_TRUE(context->designReadyCohort->valid);
  ASSERT_FALSE(context->designReadyCohort->ready.empty());
  EXPECT_EQ(context->designReadyCohort->ready.back().insertionSequence, 2u);

  // A rare process-control mutation explicitly invalidates the cached order;
  // the following arbitration therefore returns to the exact general scan.
  talos_rt_process_control_disposition disposition{};
  ASSERT_EQ(talos_rt_v1_process_control(context, 100 + cohortSize - 2,
                                        TALOS_RT_PROCESS_CONTROL_SUSPEND,
                                        &disposition),
            TALOS_RT_OK);
  EXPECT_FALSE(context->designReadyCohort->valid);
  ASSERT_EQ(talos_rt_v1_process_control(context, 100 + cohortSize - 2,
                                        TALOS_RT_PROCESS_CONTROL_RESUME,
                                        &disposition),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_TRUE(context->scheduledDesignTasks.empty());
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, DirectSignalCohortRevalidatesTimePhaseAndFinals) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 20, TALOS_RT_REGION_ACTIVE);

  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_TRUE(context->designReadyCohort->valid);

  // A new time key forces an exact rebuild. The restrictive upper bound keeps
  // the freshly validated head in place for the following phase mutation.
  ++context->schedulerTime;
  progress = true;
  ASSERT_EQ(talos_rt_run_one_design_task(context, TALOS_RT_REGION_ACTIVE, 0, 0,
                                         &progress),
            TALOS_RT_OK);
  EXPECT_FALSE(progress);
  ASSERT_TRUE(context->designReadyCohort->valid);
  EXPECT_EQ(context->designReadyCohort->schedulerTime, context->schedulerTime);

  uint64_t finalPhaseID = context->designReadyCohort->ready.back().id;
  auto indexed = context->scheduledDesignTaskIndices.find(finalPhaseID);
  ASSERT_NE(indexed, context->scheduledDesignTaskIndices.end());
  context->scheduledDesignTasks[indexed->second].phase = 1;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  EXPECT_EQ(context->terminatedDesignTasks.count(finalPhaseID), 0u);
  ASSERT_TRUE(context->designReadyCohort->valid);

  // Entering Finals rejects the active-phase cache. The sole final-phase task
  // is selected by the exact scan, while the unprofitable shape is suppressed.
  context->schedulerRunningFinals = true;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  EXPECT_EQ(context->terminatedDesignTasks.count(finalPhaseID), 1u);
  EXPECT_FALSE(context->designReadyCohort->valid);
  EXPECT_TRUE(context->designReadyCohort->suppressed);
  EXPECT_TRUE(context->designReadyCohort->persistentSuppression);
  EXPECT_TRUE(context->designReadyCohortExactScan);
  EXPECT_TRUE(context->designReadyCohort->runningFinals);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, CachedDirectSignalCohortRespectsReactiveIteration) {
  for (bool enteredReactive : {false, true}) {
    SCOPED_TRACE(enteredReactive);
    Fixture fixture;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    addReadyTerminatingDesignTasks(context, 17, TALOS_RT_REGION_REACTIVE);

    bool progress = false;
    ASSERT_EQ(talos_rt_run_one_design_task(
                  context,
                  enteredReactive ? UINT32_MAX : TALOS_RT_REGION_REACTIVE, 0, 0,
                  &progress),
              TALOS_RT_OK);
    ASSERT_EQ(progress, enteredReactive);
    ASSERT_NE(context->designReadyCohort, nullptr);
    ASSERT_TRUE(context->designReadyCohort->valid);
    ASSERT_EQ(context->scheduledDesignTasks.size(),
              enteredReactive ? 16u : 17u);

    ScheduledNBA nba;
    nba.sequence = context->nextSchedulerSequence++;
    nba.dueTime = context->schedulerTime;
    nba.execRegion = TALOS_RT_REGION_NBA;
    nba.valuePlane = reinterpret_cast<uint8_t *>(context->stateValue.data());
    nba.unknownPlane =
        reinterpret_cast<uint8_t *>(context->stateUnknown.data());
    nba.planeBitCount = fixture.execution.state_bit_count;
    nba.bitOffset =
        talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_GLOBAL, 0, 0);
    nba.bitWidth = 1;
    nba.inlinePacked = true;
    nba.inlineValue = 1;
    context->enqueueNBA(std::move(nba));
    context->nativeScheduleSingleStep = true;
    ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
    // IEEE 1800-2023 4.5: NBA precedes entry into Reactive, but once that
    // iteration starts it must wait for the remaining Reactive tasks to drain.
    EXPECT_EQ(context->stateValue.front() & 1, enteredReactive ? 0u : 1u);
    EXPECT_EQ(context->scheduledDesignTasks.size(),
              enteredReactive ? 15u : 17u);
    EXPECT_EQ(context->designReadyCohort->valid, !enteredReactive);
    context->nativeScheduleSingleStep = false;
    ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
    EXPECT_TRUE(context->scheduledDesignTasks.empty());
    EXPECT_EQ(context->stateValue.front() & 1, 1u);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, CachedDirectSignalCohortInvalidatesForPriorityWake) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 17, TALOS_RT_REGION_REACTIVE);
  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_TRUE(context->designReadyCohort->valid);

  uint64_t priorityID = context->designReadyCohort->ready.front().id;
  auto indexed = context->scheduledDesignTaskIndices.find(priorityID);
  ASSERT_NE(indexed, context->scheduledDesignTaskIndices.end());
  context->scheduledDesignTasks[indexed->second].prioritySignal = true;
  if (++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  EXPECT_EQ(context->terminatedDesignTasks.count(priorityID), 1u);
  EXPECT_FALSE(context->designReadyCohort->valid);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode,
     SimultaneousPrioritySignalWakesRemainInExactCandidateOrder) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 19, TALOS_RT_REGION_ACTIVE);

  struct {
    talos_rt_wait_record_v1 wait;
    talos_rt_wait_entry_v1 entry;
  } record{{TALOS_RT_VERSION, TALOS_RT_SUSPEND_CHANGE, 0, 1, 0, 0},
           {16, TALOS_RT_WAIT_EDGE_CHANGE, 8}};
  context->designPollCandidates.clear();
  for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
    task.signalTriggered = false;
    ASSERT_TRUE(talos_rt_register_signal_wait_unlocked(
        context, &record.wait, task.signalSubscriptions, task.signalLatch,
        task.id, true));
  }
  std::array<uint64_t, 2> priorityIDs{context->scheduledDesignTasks[0].id,
                                      context->scheduledDesignTasks[1].id};
  context->scheduledDesignTasks[0].prioritySignal = true;
  context->scheduledDesignTasks[1].prioritySignal = true;

  // Exercise the production direct-wait publication path so both equal-key
  // priority candidates become runnable in the same scheduler generation.
  talos_rt_v1_scheduler_signal(
      context, 18, 1, TALOS_RT_SIGNAL_CHANGE | TALOS_RT_SIGNAL_POSEDGE);
  ASSERT_EQ(context->designPollCandidates.size(), 19u);
  uint64_t exactFirst = 0;
  for (uint64_t candidateID : context->designPollCandidates) {
    auto indexed = context->scheduledDesignTaskIndices.find(candidateID);
    ASSERT_NE(indexed, context->scheduledDesignTaskIndices.end());
    if (context->scheduledDesignTasks[indexed->second].prioritySignal) {
      exactFirst = candidateID;
      break;
    }
  }
  ASSERT_NE(exactFirst, 0u);

  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  EXPECT_EQ(context->terminatedDesignTasks.count(exactFirst), 1u);
  ASSERT_NE(context->designReadyCohort, nullptr);
  for (uint64_t priorityID : priorityIDs) {
    EXPECT_EQ(std::count_if(context->designReadyCohort->ready.begin(),
                            context->designReadyCohort->ready.end(),
                            [&](const DesignReadyCohortEntry &entry) {
                              return entry.id == priorityID;
                            }),
              0);
    EXPECT_NE(std::find(context->designReadyCohort->slowCandidates.begin(),
                        context->designReadyCohort->slowCandidates.end(),
                        priorityID),
              context->designReadyCohort->slowCandidates.end());
  }
  // Selecting an exact slow candidate discards the ready-only cache.
  EXPECT_FALSE(context->designReadyCohort->valid);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, CachedDirectSignalCohortYieldsToUrgentTaskRequeue) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  addReadyTerminatingDesignTasks(context, 17, TALOS_RT_REGION_REACTIVE);
  bool progress = false;
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  ASSERT_TRUE(context->designReadyCohort->valid);

  // A TASK_CALL continuation is requeued as an urgent, non-signal task. Its
  // extra poll-set member must fracture the cached direct-signal shape.
  ScheduledDesignTask urgent;
  urgent.id = 999;
  urgent.function = 0;
  urgent.frame.resize(64);
  urgent.scratchOffset = 32;
  urgent.scratchSize = 32;
  urgent.started = true;
  urgent.urgent = true;
  urgent.queuedRegion = TALOS_RT_REGION_REACTIVE;
  urgent.insertionSequence = 1000;
  context->scheduledDesignTaskIndices.emplace(
      urgent.id, context->scheduledDesignTasks.size());
  context->designPollCandidates.insert(urgent.id);
  context->scheduledDesignTasks.push_back(std::move(urgent));
  ASSERT_EQ(talos_rt_run_one_design_task(context, UINT32_MAX, UINT32_MAX,
                                         UINT64_MAX, &progress),
            TALOS_RT_OK);
  ASSERT_TRUE(progress);
  EXPECT_EQ(context->terminatedDesignTasks.count(999), 1u);
  EXPECT_FALSE(context->designReadyCohort->valid);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ScheduledClockOccurrenceRejectsMalformedWaitRecords) {
  std::vector<uint8_t> bytecode = makeSignalWaitSpawnBytecode();
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             65,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  std::array<uint32_t, 1> continuations{{0}};
  talos_rt_frame_layout_v1 layout{TALOS_RT_VERSION,     0, 8, 8, nullptr, 0, 1,
                                  continuations.data(), 0};
  layout.checksum = frameChecksum(layout);
  talos_rt_process_descriptor_v1 descriptor{
      {TALOS_RT_DESCRIPTOR_PROCESS, 0, 72},
      TALOS_RT_VERSION,
      0,
      TALOS_RT_TIER_MASK_BYTECODE,
      0,
      &layout,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      &execution,
      &entry};

  auto expectInvalid =
      [&](uint32_t count, uint64_t payload, uint64_t conditionMask,
          talos_rt_wait_edge_kind conditionEdge, uint32_t conditionWidth) {
        talos_rt_context *context = nullptr;
        ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
                  TALOS_RT_OK);
        talos_rt_process_instance_v1 *instance = nullptr;
        ASSERT_EQ(talos_rt_v1_process_instance_create(&descriptor, &instance),
                  TALOS_RT_OK);
        uint64_t capturedHandle = 16;
        std::memcpy(instance->frame, &capturedHandle, sizeof(capturedHandle));
        talos_rt_fragment_action_v1 action{};
        ASSERT_EQ(talos_rt_v1_process_instance_execute(
                      instance, context, TALOS_RT_TIER_BYTECODE, &action),
                  TALOS_RT_OK);
        ASSERT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
        ASSERT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
        ASSERT_EQ(context->scheduledDesignTasks.size(), 1u);
        ScheduledDesignTask &task = context->scheduledDesignTasks.front();
        size_t requiredWaitEnd = 8 + sizeof(talos_rt_wait_record_v1) +
                                 2 * sizeof(talos_rt_wait_entry_v1);
        task.frame.resize(std::max(task.frame.size(), requiredWaitEnd));
        task.scratchOffset =
            std::max<uint64_t>(task.scratchOffset, requiredWaitEnd);
        ASSERT_LE(8 + sizeof(talos_rt_wait_record_v1) +
                      2 * sizeof(talos_rt_wait_entry_v1),
                  task.scratchOffset);
        auto *wait =
            reinterpret_cast<talos_rt_wait_record_v1 *>(task.frame.data() + 8);
        auto *entries = reinterpret_cast<talos_rt_wait_entry_v1 *>(wait + 1);
        *wait = {TALOS_RT_VERSION,
                 TALOS_RT_SUSPEND_EDGE,
                 TALOS_RT_WAIT_CLOCK_OCCURRENCE,
                 count,
                 payload,
                 conditionMask};
        entries[0] = {16, TALOS_RT_WAIT_EDGE_POSEDGE, 1};
        entries[1] = {17, conditionEdge, conditionWidth};
        EXPECT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_INVALID_FRAME);
        talos_rt_v1_context_destroy(context);
      };

  expectInvalid(1, 0, 0, TALOS_RT_WAIT_EDGE_NONE, 1);
  expectInvalid(0, 1, 0, TALOS_RT_WAIT_EDGE_NONE, 1);
  expectInvalid(2, 1, 2, TALOS_RT_WAIT_EDGE_NONE, 1);
  expectInvalid(2, 1, 1, TALOS_RT_WAIT_EDGE_POSEDGE, 1);
  expectInvalid(2, 1, 1, TALOS_RT_WAIT_EDGE_NONE, 0);
}

TEST(DesignBytecode, BlockingStorePreservesSparseTransitionCoordinates) {
  Fixture fixture;
  fixture.bytecode = makeSchedulerBytecode();
  size_t codeOffset = get64(fixture.bytecode, 72);
  size_t constantOffset = get64(fixture.bytecode, 104);
  instruction(fixture.bytecode, codeOffset, 3, TALOS_RT_DB_STORE_STATE, 0, 0, 1,
              0);
  put64(fixture.bytecode, constantOffset, UINT64_C(0xa7));
  put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  fixture.entry = {&fixture.execution, 0, 0};
  fixture.layout.frame_size = 0;
  fixture.layout.checksum = frameChecksum(fixture.layout);
  fixture.descriptor.frame_layout = &fixture.layout;
  fixture.descriptor.execution = &fixture.execution;
  fixture.descriptor.design_bytecode = &fixture.entry;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  context->forceMask.resize(2);
  context->forceMask[0] = UINT64_C(1) << 1;
  context->recountOverrideBits();

  struct {
    talos_rt_wait_record_v1 wait;
    talos_rt_wait_entry_v1 entry;
  } waitRecord{{TALOS_RT_VERSION, TALOS_RT_SUSPEND_EDGE, 0, 1, 0, 0},
               {7, TALOS_RT_WAIT_EDGE_POSEDGE, 1}};
  std::vector<std::unique_ptr<SignalSubscription>> subscriptions;
  std::unique_ptr<SignalWaitLatch> latch;
  ASSERT_TRUE(talos_rt_register_signal_wait_unlocked(context, &waitRecord.wait,
                                                     subscriptions, latch));

  talos_rt_process_instance_v1 *instance = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor, &instance),
            TALOS_RT_OK);
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                instance, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  ASSERT_TRUE(latch);
  EXPECT_TRUE(latch->triggered);
  EXPECT_EQ(context->stateValue[0] & UINT64_C(0xff), UINT64_C(0xa5));
  EXPECT_EQ(context->stateValue[0] & (UINT64_C(1) << 1), 0u);

  talos_rt_unregister_signal_wait_unlocked(context, subscriptions);
  EXPECT_EQ(talos_rt_v1_process_instance_destroy(instance), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, MixedTierSchedulerUsesRegionRankAndInsertionKey) {
  std::vector<uint8_t> bytecode = makeAutomaticSpawnBytecode(10);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             65,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  std::array<uint32_t, 1> continuations{{0}};
  talos_rt_frame_layout_v1 bytecodeLayout{
      TALOS_RT_VERSION, 0, 8, 8, nullptr, 0, 1, continuations.data(), 0};
  bytecodeLayout.checksum = frameChecksum(bytecodeLayout);
  talos_rt_design_bytecode_entry_v1 entry{&execution, 0, 0};
  talos_rt_process_descriptor_v1 bytecodeDescriptor{
      {TALOS_RT_DESCRIPTOR_PROCESS, 0, 81},
      TALOS_RT_VERSION,
      0,
      TALOS_RT_TIER_MASK_BYTECODE,
      0,
      &bytecodeLayout,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      &execution,
      &entry};

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  std::array<uint8_t, 9> initial{};
  ASSERT_EQ(talos_rt_v1_native_state_alloc(context, 65, initial.data(),
                                           initial.data(),
                                           &mixedTierObservedHandle),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_retain(context, mixedTierObservedHandle),
            TALOS_RT_OK);

  // Execute the bytecode root directly. It enqueues a rank-10 bytecode child
  // before the rank-5 native process is registered.
  talos_rt_process_instance_v1 *root = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&bytecodeDescriptor, &root),
            TALOS_RT_OK);
  void *frame = nullptr;
  uint64_t frameSize = 0;
  ASSERT_EQ(talos_rt_v1_process_instance_frame(root, &frame, &frameSize),
            TALOS_RT_OK);
  ASSERT_EQ(frameSize, 8u);
  std::memcpy(frame, &mixedTierObservedHandle, sizeof(mixedTierObservedHandle));
  talos_rt_fragment_action_v1 action{};
  ASSERT_EQ(talos_rt_v1_process_instance_execute(
                root, context, TALOS_RT_TIER_BYTECODE, &action),
            TALOS_RT_OK);
  ASSERT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
  ASSERT_EQ(talos_rt_v1_process_instance_destroy(root), TALOS_RT_OK);

  talos_rt_frame_layout_v1 nativeLayout{
      TALOS_RT_VERSION, 0, 0, 1, nullptr, 0, 1, continuations.data(), 0};
  nativeLayout.checksum = frameChecksum(nativeLayout);
  talos_rt_process_descriptor_v1 nativeDescriptor{
      {TALOS_RT_DESCRIPTOR_PROCESS, 0, 82},
      TALOS_RT_VERSION,
      0,
      TALOS_RT_TIER_MASK_NATIVE,
      0,
      &nativeLayout,
      mixedTierRequirements,
      mixedTierExecute,
      mixedTierDestroy,
      nullptr,
      nullptr,
      nullptr};
  talos_rt_process_instance_v1 *native = nullptr;
  ASSERT_EQ(talos_rt_v1_process_instance_create(&nativeDescriptor, &native),
            TALOS_RT_OK);
  mixedTierObservedValue = UINT8_MAX;
  ASSERT_EQ(talos_rt_v1_scheduler_add_ranked(context, native, 0, 5),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  EXPECT_EQ(mixedTierObservedValue, 0);

  std::array<uint8_t, 9> dummy{}, value{};
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(context, dummy.data(), 65,
                                                mixedTierObservedHandle, 65, 0,
                                                0, value.data()),
            TALOS_RT_OK);
  EXPECT_EQ(value[0], 0xf0);
  ASSERT_EQ(
      talos_rt_v1_native_state_release(context, mixedTierObservedHandle, 0),
      TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
  mixedTierObservedHandle = UINT64_MAX;
}

TEST(DesignBytecode, EventWordsRoundTripCanonicalHandles) {
  using namespace talos::designbytecode;
  for (uint64_t identity :
       {uint64_t{0}, uint64_t{37}, TALOS_RT_STABLE_HANDLE_PREPONED_EVENT,
        TALOS_RT_STABLE_HANDLE_DYNAMIC_EVENT_TAG | uint64_t{77}, UINT64_MAX}) {
    std::array<uint8_t, 32> record{};
    ASSERT_TRUE(decodeCanonicalEventHandle(identity, record.data()));
    EXPECT_EQ(read32(record.data()), TALOS_RT_DESCRIPTOR_EVENT);
    uint64_t encoded = 0;
    ASSERT_TRUE(encodeCanonicalHandle(record.data(), encoded));
    EXPECT_EQ(encoded, identity);
  }
}

// A process reads a class reference, converts its representation to a builtin
// base reference, and writes the same identity back to its canonical frame.
std::vector<uint8_t>
makeBuiltinUpcastBytecode(uint8_t sourceFlags, uint8_t destinationFlags,
                          uint16_t opcode = TALOS_RT_DB_BITCAST) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(2);
  constexpr size_t continuationOffset = codeOffset + 4 * 32;
  std::vector<uint8_t> bytes(continuationOffset + 24, 0);
  std::memcpy(bytes.data(), "OBBCDS1\0", 8);
  put32(bytes, 8, TALOS_RT_VERSION);
  put32(bytes, 16, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);
  put64(bytes, 24, bytes.size());
  put64(bytes, 40, functionOffset);
  put64(bytes, 48, 1);
  put64(bytes, 56, layoutOffset);
  put64(bytes, 64, 2);
  put64(bytes, 72, codeOffset);
  put64(bytes, 80, 4);
  put64(bytes, 88, continuationOffset);
  put64(bytes, 104, continuationOffset);
  put64(bytes, 120, continuationOffset);
  put64(bytes, 128, 1);
  for (size_t offset = 136; offset < 200; offset += 16)
    put64(bytes, offset, bytes.size());
  put64(bytes, functionOffset, 1);
  put64(bytes, functionOffset + 24, 4);
  put64(bytes, functionOffset + 40, 2);
  put64(bytes, functionOffset + 56, 16);
  put64(bytes, functionOffset + 64, 8);
  put64(bytes, functionOffset + 80, 1);
  put64(bytes, functionOffset + 88,
        TALOS_RT_DESIGN_FUNCTION_PROCESS | (uint64_t{16} << 1));
  putShapeTable(bytes, layoutOffset, 2);
  for (unsigned index = 0; index != 2; ++index)
    putLayout(bytes, layoutOffset, 2, index, TALOS_RT_DBREG_MANAGED, 64,
              index * 8, 8, index ? destinationFlags : sourceFlags);
  instruction(bytes, codeOffset, 0, TALOS_RT_DB_LOAD_FRAME);
  instruction(bytes, codeOffset, 1, opcode, 0, 1, 0);
  instruction(bytes, codeOffset, 2, TALOS_RT_DB_STORE_FRAME, 0, 0, 1, 0, 0, 0,
              8);
  instruction(bytes, codeOffset, 3, TALOS_RT_DB_TERMINATE);
  put64(bytes, 32, imageChecksum(bytes));
  return bytes;
}

TEST(DesignBytecode, BuiltinUpcastChecksIdentityAndAncestry) {
  for (uint8_t flags : {TALOS_RT_DBREG_MAILBOX, TALOS_RT_DBREG_SEMAPHORE}) {
    SCOPED_TRACE(static_cast<unsigned>(flags));
    Fixture fixture;
    fixture.bytecode =
        makeBuiltinUpcastBytecode(TALOS_RT_DBREG_CLASS_HANDLE, flags);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    talos_rt_gc_lane_v1 *lane = nullptr;
    ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
    talos_rt_trace_entry_v1 trace{8,
                                  0,
                                  1,
                                  TALOS_RT_TRACE_STRONG,
                                  static_cast<talos_rt_managed_slot_kind_v1>(
                                      flags == TALOS_RT_DBREG_MAILBOX
                                          ? TALOS_RT_MANAGED_SLOT_MAILBOX
                                          : TALOS_RT_MANAGED_SLOT_SEMAPHORE),
                                  nullptr};
    talos_rt_trace_layout_v1 layout{TALOS_RT_VERSION, 0, 16, 8, &trace, 1};
    talos_rt_class_descriptor_v1 base{};
    base.version = TALOS_RT_VERSION;
    base.class_id = 1;
    base.instance_size = 16;
    base.instance_alignment = 8;
    base.layout = &layout;
    base.builtin_base_kind = flags == TALOS_RT_DBREG_MAILBOX
                                 ? TALOS_RT_BUILTIN_CLASS_MAILBOX
                                 : TALOS_RT_BUILTIN_CLASS_SEMAPHORE;
    base.builtin_base_offset = 8;
    talos_rt_class_descriptor_v1 derived = base;
    derived.class_id = 2;
    derived.base = &base;
    derived.builtin_base_kind = TALOS_RT_BUILTIN_CLASS_NONE;
    derived.builtin_base_offset = 0;
    talos_rt_class_descriptor_v1 unrelated = derived;
    unrelated.class_id = 3;
    unrelated.base = nullptr;
    unrelated.layout = nullptr;
    for (const auto *descriptor : {&base, &derived, &unrelated})
      ASSERT_EQ(talos_rt_v1_class_register(context, descriptor), TALOS_RT_OK);
    talos_rt_object_v1 *object = nullptr;
    talos_rt_gc_root_v1 root{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &object), TALOS_RT_OK);
    auto execute = [&](talos_rt_object_v1 *input, talos_rt_status expected) {
      std::array<uint64_t, 4> frame{talos_rt_managed_word_from_object(input),
                                    UINT64_MAX, 0, 0};
      talos_rt_fragment_action_v1 action{};
      EXPECT_EQ(talos_rt_execute_design_bytecode(fixture.entry, context,
                                                 frame.data(), sizeof(frame),
                                                 16, 16, 0, 0, &action),
                expected);
      if (expected == TALOS_RT_OK) {
        EXPECT_EQ(frame[1], frame[0]);
        EXPECT_EQ(action.kind, TALOS_RT_FRAGMENT_TERMINATE);
      } else {
        EXPECT_EQ(frame[1], UINT64_MAX);
      }
    };
    execute(nullptr, TALOS_RT_OK);
    for (const auto *descriptor : {&base, &derived, &unrelated}) {
      ASSERT_EQ(talos_rt_v1_object_allocate(lane, descriptor, &object),
                TALOS_RT_OK);
      execute(object, descriptor == &unrelated ? TALOS_RT_INVALID_BYTECODE
                                               : TALOS_RT_OK);
    }
    // A direct builtin cannot masquerade as the class source of an upcast.
    ASSERT_EQ(talos_rt_v1_semaphore_create(lane, 0, &object), TALOS_RT_OK);
    execute(object, TALOS_RT_INVALID_BYTECODE);
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, RejectsInvalidManagedBitcastsAndInexactMoves) {
  const std::pair<uint8_t, uint8_t> invalid[] = {
      {TALOS_RT_DBREG_MAILBOX, TALOS_RT_DBREG_CLASS_HANDLE},
      {TALOS_RT_DBREG_SEMAPHORE, TALOS_RT_DBREG_CLASS_HANDLE},
      {TALOS_RT_DBREG_MAILBOX, TALOS_RT_DBREG_SEMAPHORE},
      {TALOS_RT_DBREG_CLASS_HANDLE, 0},
      {0, TALOS_RT_DBREG_MAILBOX},
      {TALOS_RT_DBREG_CLASS_HANDLE, TALOS_RT_DBREG_CLASS_HANDLE}};
  auto validate = [](uint8_t source, uint8_t destination, uint16_t opcode) {
    Fixture fixture;
    fixture.bytecode = makeBuiltinUpcastBytecode(source, destination, opcode);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    uint64_t scratchSize = 0, scratchAlignment = 0;
    return talos_rt_validate_design_bytecode(fixture.entry, nullptr,
                                             &scratchSize, &scratchAlignment);
  };
  for (auto [source, destination] : invalid)
    EXPECT_EQ(validate(source, destination, TALOS_RT_DB_BITCAST),
              TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(validate(TALOS_RT_DBREG_CLASS_HANDLE, TALOS_RT_DBREG_MAILBOX,
                     TALOS_RT_DB_MOVE),
            TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(validate(TALOS_RT_DBREG_CLASS_HANDLE, TALOS_RT_DBREG_SEMAPHORE,
                     TALOS_RT_DB_MOVE),
            TALOS_RT_INVALID_BYTECODE);
}

// Two-tier B4: a layout record is {shape index, frame offset} and registers
// share shapes. Registers 0 and 1 of the comparison image have equal shapes,
// so register 1 may name shape 0 (shape 1 stays valid but unreferenced). A
// shape index past the table, a shape with nonzero reserved bits, and a frame
// offset that is misaligned or overlaps the previous register are rejected.
TEST(DesignBytecode, LayoutRecordsShareShapes) {
  auto validate = [](std::vector<uint8_t> bytes) {
    Fixture fixture;
    put64(bytes, 32, imageChecksum(bytes));
    fixture.bytecode = std::move(bytes);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    uint64_t scratchSize = 0;
    uint64_t scratchAlignment = 0;
    return talos_rt_validate_design_bytecode(fixture.entry, nullptr,
                                             &scratchSize, &scratchAlignment);
  };
  std::vector<uint8_t> valid =
      makeComparisonBytecode(TALOS_RT_DBREG_LOGIC, TALOS_RT_DB_CMP_EQ);
  ASSERT_EQ(get64(valid, 208), 3u);
  EXPECT_EQ(validate(valid), TALOS_RT_OK);

  std::vector<uint8_t> shared = valid;
  put32(shared, layoutRecordAt(shared, 1), 0);
  EXPECT_EQ(validate(shared), TALOS_RT_OK);

  std::vector<uint8_t> missing = valid;
  put32(missing, layoutRecordAt(missing, 1), 3);
  EXPECT_EQ(validate(std::move(missing)), TALOS_RT_INVALID_BYTECODE);

  std::vector<uint8_t> reserved = valid;
  put16(reserved, shapeAt(reserved, 1) + 2, 1);
  EXPECT_EQ(validate(std::move(reserved)), TALOS_RT_INVALID_BYTECODE);

  std::vector<uint8_t> unreferenced = shared;
  put32(unreferenced, shapeAt(unreferenced, 1) + 4, 0);
  EXPECT_EQ(validate(std::move(unreferenced)), TALOS_RT_INVALID_BYTECODE);

  std::vector<uint8_t> misaligned = valid;
  put32(misaligned, layoutRecordAt(misaligned, 1) + 4, 20);
  EXPECT_EQ(validate(std::move(misaligned)), TALOS_RT_INVALID_BYTECODE);

  std::vector<uint8_t> overlapping = valid;
  put32(overlapping, layoutRecordAt(overlapping, 1) + 4, 8);
  EXPECT_EQ(validate(std::move(overlapping)), TALOS_RT_INVALID_BYTECODE);

  // The shape table follows the layout records exactly (canonical tables).
  std::vector<uint8_t> displaced = valid;
  put64(displaced, 200, get64(valid, 200) + 8);
  EXPECT_EQ(validate(std::move(displaced)), TALOS_RT_INVALID_BYTECODE);
}

TEST(DesignBytecode, OpaqueHandleRegistersRequireCanonicalGeometry) {
  struct Case {
    uint8_t kind, flags;
    uint32_t width;
    uint64_t size;
    talos_rt_status expected;
  };
  const Case cases[] = {
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_MAILBOX, 64, 8, TALOS_RT_OK},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_MAILBOX, 32, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_MAILBOX, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_MAILBOX | TALOS_RT_DBREG_SIGNED,
       64, 8, TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED,
       TALOS_RT_DBREG_MAILBOX | TALOS_RT_DBREG_CLASS_HANDLE, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_SEMAPHORE, 64, 8, TALOS_RT_OK},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_SEMAPHORE, 32, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_SEMAPHORE, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_SEMAPHORE | TALOS_RT_DBREG_SIGNED,
       64, 8, TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED,
       TALOS_RT_DBREG_SEMAPHORE | TALOS_RT_DBREG_CLASS_HANDLE, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_VIRTUAL_INTERFACE, 64, 8,
       TALOS_RT_OK},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_VIRTUAL_INTERFACE, 32, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_VIRTUAL_INTERFACE, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS,
       TALOS_RT_DBREG_VIRTUAL_INTERFACE | TALOS_RT_DBREG_SIGNED, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS,
       TALOS_RT_DBREG_VIRTUAL_INTERFACE | TALOS_RT_DBREG_CHANDLE, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS,
       TALOS_RT_DBREG_VIRTUAL_INTERFACE | TALOS_RT_DBREG_COVERGROUP, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS,
       TALOS_RT_DBREG_VIRTUAL_INTERFACE | TALOS_RT_DBREG_PROCESS, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_PROCESS, 64, 8, TALOS_RT_OK},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_PROCESS, 32, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_PROCESS, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_PROCESS | TALOS_RT_DBREG_SIGNED, 64,
       8, TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_PROCESS | TALOS_RT_DBREG_COVERGROUP,
       64, 8, TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_PROCESS | TALOS_RT_DBREG_CHANDLE, 64,
       8, TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_COVERGROUP, 64, 8, TALOS_RT_OK},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_COVERGROUP, 32, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_COVERGROUP, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_COVERGROUP | TALOS_RT_DBREG_SIGNED,
       64, 8, TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_COVERGROUP | TALOS_RT_DBREG_CHANDLE,
       64, 8, TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_CHANDLE, 64, 8, TALOS_RT_OK},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_CHANDLE, 32, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_LOGIC, TALOS_RT_DBREG_CHANDLE, 65, 32,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_MANAGED, TALOS_RT_DBREG_CHANDLE, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_CHANDLE | TALOS_RT_DBREG_SIGNED, 64,
       8, TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_HANDLE, TALOS_RT_DBREG_EVENT, 256, 32, TALOS_RT_OK},
      {TALOS_RT_DBREG_BITS, TALOS_RT_DBREG_EVENT, 64, 8,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_HANDLE, TALOS_RT_DBREG_EVENT, 128, 32,
       TALOS_RT_INVALID_DESIGN},
      {TALOS_RT_DBREG_HANDLE, TALOS_RT_DBREG_EVENT | TALOS_RT_DBREG_SIGNED, 256,
       32, TALOS_RT_INVALID_DESIGN}};
  for (const auto &test : cases) {
    Fixture fixture;
    size_t shape = shapeAt(fixture.bytecode, 0);
    fixture.bytecode[shape] = test.kind;
    fixture.bytecode[shape + 1] = test.flags;
    put32(fixture.bytecode, shape + 4, test.width);
    put64(fixture.bytecode, shape + 8, test.size);
    if (test.kind == TALOS_RT_DBREG_HANDLE)
      put16(fixture.bytecode, get64(fixture.bytecode, 72) + 32 + 2,
            TALOS_RT_DESCRIPTOR_EVENT);
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    talos_rt_context *context = nullptr;
    EXPECT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        test.expected);
    if (test.expected == TALOS_RT_OK)
      ASSERT_NE(context, nullptr);
    else
      EXPECT_EQ(context, nullptr);
    if (context)
      talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignBytecode, RejectsNonCanonicalTablesAndUncallableFunctions) {
  auto rejected = [](Fixture &fixture) {
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    fixture.entry.execution = &fixture.execution;
    talos_rt_context *context = nullptr;
    EXPECT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_INVALID_DESIGN);
    EXPECT_EQ(context, nullptr);
  };

  Fixture reservedHeader;
  put32(reservedHeader.bytecode, 20, 1);
  rejected(reservedHeader);

  Fixture redundantVersion;
  put32(redundantVersion.bytecode, 12, 1);
  rejected(redundantVersion);

  Fixture overlappingTable;
  put64(overlappingTable.bytecode, 56, 192);
  rejected(overlappingTable);

  Fixture noEntryContinuation;
  put64(noEntryContinuation.bytecode, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE + 80,
        0);
  rejected(noEntryContinuation);

  Fixture reservedLayout;
  // The reserved bits of register 0's shape.
  put16(reservedLayout.bytecode, shapeAt(reservedLayout.bytecode, 0) + 2, 1);
  rejected(reservedLayout);

  Fixture oversizedScheduleRank;
  put64(oversizedScheduleRank.bytecode,
        TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE + 8, UINT64_C(1) << 32);
  rejected(oversizedScheduleRank);

  Fixture reservedContinuation;
  size_t continuation = get64(reservedContinuation.bytecode, 120);
  put32(reservedContinuation.bytecode, continuation + 20, 1);
  rejected(reservedContinuation);

  Fixture finalNonProcess;
  put64(finalNonProcess.bytecode, TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE + 88,
        TALOS_RT_DESIGN_FUNCTION_FINAL);
  rejected(finalNonProcess);

  auto connected = [](Fixture &fixture) {
    fixture.bytecode = makeConnectedDriverBytecode();
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.state_bit_count = 195;
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    fixture.entry = {&fixture.execution, 0, 0};
  };
  Fixture invalidDriverStrength;
  connected(invalidDriverStrength);
  size_t strengthState = get64(invalidDriverStrength.bytecode, 168);
  put32(invalidDriverStrength.bytecode, strengthState + 64 + 4, 1u | (9u << 3));
  rejected(invalidDriverStrength);

  Fixture invalidNetResolution;
  connected(invalidNetResolution);
  size_t invalidNetState = get64(invalidNetResolution.bytecode, 168);
  put32(invalidNetResolution.bytecode, invalidNetState + 4,
        1u | resolutionFlags(10, false));
  rejected(invalidNetResolution);

  Fixture chargeStrengthOnWire;
  connected(chargeStrengthOnWire);
  size_t chargeStrengthState = get64(chargeStrengthOnWire.bytecode, 168);
  put32(chargeStrengthOnWire.bytecode, chargeStrengthState + 4, 1u | (1u << 7));
  rejected(chargeStrengthOnWire);

  Fixture twoStateTrireg;
  twoStateTrireg.bytecode = makeStrengthDriverBytecode(9);
  size_t twoStateTriregState = get64(twoStateTrireg.bytecode, 168);
  put32(twoStateTrireg.bytecode, twoStateTriregState + 4,
        resolutionFlags(9, false));
  twoStateTrireg.execution.state_bit_count = 260;
  rejected(twoStateTrireg);

  Fixture misalignedConnectivity;
  connected(misalignedConnectivity);
  put64(misalignedConnectivity.bytecode, 184,
        misalignedConnectivity.bytecode.size() - 31);
  rejected(misalignedConnectivity);

  Fixture unknownConnectivityNet;
  connected(unknownConnectivityNet);
  size_t connectivity = unknownConnectivityNet.bytecode.size() - 32;
  put64(unknownConnectivityNet.bytecode, connectivity + 8, 195);
  rejected(unknownConnectivityNet);

  Fixture invalidOrientation;
  connected(invalidOrientation);
  connectivity = invalidOrientation.bytecode.size() - 32;
  invalidOrientation.bytecode[connectivity + 26] = 8;
  rejected(invalidOrientation);

  Fixture incompatibleKinds;
  connected(incompatibleKinds);
  connectivity = incompatibleKinds.bytecode.size() - 32;
  incompatibleKinds.bytecode[connectivity + 24] = 2;
  rejected(incompatibleKinds);

  Fixture missingWiredDominance;
  missingWiredDominance.bytecode = makeMixedWiredDriverBytecode(false);
  missingWiredDominance.execution.bytecode =
      missingWiredDominance.bytecode.data();
  missingWiredDominance.execution.bytecode_size =
      missingWiredDominance.bytecode.size();
  missingWiredDominance.execution.state_bit_count = 260;
  missingWiredDominance.execution.checksum =
      imageChecksum(missingWiredDominance.bytecode);
  missingWiredDominance.entry = {&missingWiredDominance.execution, 0, 0};
  connectivity = missingWiredDominance.bytecode.size() - 32;
  missingWiredDominance.bytecode[connectivity + 26] = 0;
  rejected(missingWiredDominance);

  Fixture missingSameKindDominance;
  missingSameKindDominance.bytecode = makeMultiSinkWiredDriverBytecode();
  connectivity = get64(missingSameKindDominance.bytecode, 184);
  size_t sameKindConnectivityEnd = missingSameKindDominance.bytecode.size();
  missingSameKindDominance.bytecode.resize(sameKindConnectivityEnd + 32, 0);
  put64(missingSameKindDominance.bytecode, sameKindConnectivityEnd, 65);
  put64(missingSameKindDominance.bytecode, sameKindConnectivityEnd + 8, 130);
  put64(missingSameKindDominance.bytecode, sameKindConnectivityEnd + 16, 65);
  missingSameKindDominance.bytecode[sameKindConnectivityEnd + 24] = 3;
  missingSameKindDominance.bytecode[sameKindConnectivityEnd + 25] = 3;
  put64(missingSameKindDominance.bytecode, 24,
        missingSameKindDominance.bytecode.size());
  put64(missingSameKindDominance.bytecode, 192, 131);
  missingSameKindDominance.execution.state_bit_count = 260;
  rejected(missingSameKindDominance);

  Fixture cyclicWiredDominance;
  cyclicWiredDominance.bytecode = makeMultiSinkWiredDriverBytecode();
  size_t cyclicState = get64(cyclicWiredDominance.bytecode, 168);
  connectivity = get64(cyclicWiredDominance.bytecode, 184);
  put32(cyclicWiredDominance.bytecode, cyclicState + 4,
        1u | resolutionFlags(3, false));
  put32(cyclicWiredDominance.bytecode, cyclicState + 64 + 4,
        1u | resolutionFlags(4, false));
  for (uint64_t bit = 0; bit != 65; ++bit) {
    size_t first = connectivity + bit * 2 * 32;
    cyclicWiredDominance.bytecode[first + 24] = 3;
    cyclicWiredDominance.bytecode[first + 25] = 3;
    cyclicWiredDominance.bytecode[first + 26] = 6;
    cyclicWiredDominance.bytecode[first + 32 + 24] = 3;
    cyclicWiredDominance.bytecode[first + 32 + 25] = 4;
    cyclicWiredDominance.bytecode[first + 32 + 26] = 2;
  }
  size_t cyclicConnectivityEnd = cyclicWiredDominance.bytecode.size();
  cyclicWiredDominance.bytecode.resize(cyclicConnectivityEnd + 32, 0);
  put64(cyclicWiredDominance.bytecode, cyclicConnectivityEnd, 65);
  put64(cyclicWiredDominance.bytecode, cyclicConnectivityEnd + 8, 130);
  put64(cyclicWiredDominance.bytecode, cyclicConnectivityEnd + 16, 65);
  cyclicWiredDominance.bytecode[cyclicConnectivityEnd + 24] = 3;
  cyclicWiredDominance.bytecode[cyclicConnectivityEnd + 25] = 4;
  cyclicWiredDominance.bytecode[cyclicConnectivityEnd + 26] = 6;
  put64(cyclicWiredDominance.bytecode, 24,
        cyclicWiredDominance.bytecode.size());
  put64(cyclicWiredDominance.bytecode, 192, 131);
  cyclicWiredDominance.execution.state_bit_count = 260;
  rejected(cyclicWiredDominance);

  Fixture incompatibleStateDomains;
  connected(incompatibleStateDomains);
  size_t state = get64(incompatibleStateDomains.bytecode, 168);
  put32(incompatibleStateDomains.bytecode, state + 32 + 4, 0);
  rejected(incompatibleStateDomains);

  Fixture swappedConnectivityEndpoints;
  connected(swappedConnectivityEndpoints);
  connectivity = swappedConnectivityEndpoints.bytecode.size() - 32;
  put64(swappedConnectivityEndpoints.bytecode, connectivity, 65);
  put64(swappedConnectivityEndpoints.bytecode, connectivity + 8, 0);
  rejected(swappedConnectivityEndpoints);

  Fixture selfConnectivity;
  connected(selfConnectivity);
  connectivity = selfConnectivity.bytecode.size() - 32;
  put64(selfConnectivity.bytecode, connectivity + 8, 0);
  rejected(selfConnectivity);

  Fixture overlappingScalarConnectivity;
  connected(overlappingScalarConnectivity);
  connectivity = overlappingScalarConnectivity.bytecode.size() - 32;
  overlappingScalarConnectivity.bytecode.resize(
      overlappingScalarConnectivity.bytecode.size() + 32, 0);
  put64(overlappingScalarConnectivity.bytecode, connectivity + 16, 33);
  put64(overlappingScalarConnectivity.bytecode, connectivity + 32, 32);
  put64(overlappingScalarConnectivity.bytecode, connectivity + 40, 97);
  put64(overlappingScalarConnectivity.bytecode, connectivity + 48, 33);
  put64(overlappingScalarConnectivity.bytecode, 24,
        overlappingScalarConnectivity.bytecode.size());
  put64(overlappingScalarConnectivity.bytecode, 192, 2);
  rejected(overlappingScalarConnectivity);

  Fixture uncoalescedConnectivity;
  connected(uncoalescedConnectivity);
  connectivity = uncoalescedConnectivity.bytecode.size() - 32;
  uncoalescedConnectivity.bytecode.resize(
      uncoalescedConnectivity.bytecode.size() + 32, 0);
  put64(uncoalescedConnectivity.bytecode, connectivity + 16, 32);
  put64(uncoalescedConnectivity.bytecode, connectivity + 32, 32);
  put64(uncoalescedConnectivity.bytecode, connectivity + 40, 97);
  put64(uncoalescedConnectivity.bytecode, connectivity + 48, 33);
  put64(uncoalescedConnectivity.bytecode, 24,
        uncoalescedConnectivity.bytecode.size());
  put64(uncoalescedConnectivity.bytecode, 192, 2);
  rejected(uncoalescedConnectivity);

  Fixture abusiveConnectivityCount;
  connected(abusiveConnectivityCount);
  put64(abusiveConnectivityCount.bytecode, 192, UINT64_MAX);
  rejected(abusiveConnectivityCount);

  Fixture truncatedConnectivity;
  connected(truncatedConnectivity);
  truncatedConnectivity.bytecode.pop_back();
  put64(truncatedConnectivity.bytecode, 24,
        truncatedConnectivity.bytecode.size());
  rejected(truncatedConnectivity);

  Fixture overlappingUWireDrivers;
  overlappingUWireDrivers.bytecode = makeMixedUWireDriverBytecode(true);
  overlappingUWireDrivers.execution.bytecode =
      overlappingUWireDrivers.bytecode.data();
  overlappingUWireDrivers.execution.bytecode_size =
      overlappingUWireDrivers.bytecode.size();
  overlappingUWireDrivers.execution.state_bit_count = 195;
  overlappingUWireDrivers.execution.checksum =
      imageChecksum(overlappingUWireDrivers.bytecode);
  overlappingUWireDrivers.entry = {&overlappingUWireDrivers.execution, 0, 0};
  rejected(overlappingUWireDrivers);
}

TEST(DesignBytecode, InitializationBitsetsCoverWordBoundariesAndCFGJoins) {
  auto validate = [](std::vector<uint8_t> bytecode) {
    Fixture fixture;
    fixture.bytecode = std::move(bytecode);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    fixture.entry = {&fixture.execution, 0, 0};
    uint64_t scratchSize = 0;
    uint64_t scratchAlignment = 0;
    return talos_rt_validate_design_bytecode(fixture.entry, nullptr,
                                             &scratchSize, &scratchAlignment);
  };

  EXPECT_EQ(validate(makeInitializationBoundaryBytecode(false)), TALOS_RT_OK);
  EXPECT_EQ(validate(makeInitializationBoundaryBytecode(true)),
            TALOS_RT_INVALID_BYTECODE);
}

TEST(DesignBytecode, ValidatesComparisonResultDomains) {
  auto validate = [](uint8_t resultKind, uint16_t comparisonKind) {
    Fixture fixture;
    fixture.bytecode = makeComparisonBytecode(resultKind, comparisonKind);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    uint64_t scratchSize = 0;
    uint64_t scratchAlignment = 0;
    return talos_rt_validate_design_bytecode(fixture.entry, nullptr,
                                             &scratchSize, &scratchAlignment);
  };

  EXPECT_EQ(validate(TALOS_RT_DBREG_LOGIC, TALOS_RT_DB_CMP_WILD_EQ),
            TALOS_RT_OK);
  EXPECT_EQ(validate(TALOS_RT_DBREG_BITS, TALOS_RT_DB_CMP_WILD_EQ),
            TALOS_RT_OK);
  EXPECT_EQ(validate(TALOS_RT_DBREG_BITS, TALOS_RT_DB_CMP_CASEZ_EQ),
            TALOS_RT_OK);
  EXPECT_EQ(validate(TALOS_RT_DBREG_LOGIC, TALOS_RT_DB_CMP_CASEZ_EQ),
            TALOS_RT_INVALID_BYTECODE);
}

TEST(DesignBytecode, RejectsUserTaskSlotOutsideReflectionInventory) {
  using BytecodeHeader = talos_rt_design_bytecode_header_v1;
  using talos::designbytecode::IntrinsicSignature;
  using talos::designbytecode::IntrinsicSite;
  using talos::designbytecode::read64;
  Fixture fixture;
  fixture.bytecode = makeDynamicScanIntrinsicBytecode(
      TALOS_RT_INTRINSIC_V1_SCAN_DYNAMIC_VALIDATE);
  size_t intrinsicOffset = read64(fixture.bytecode.data() +
                                  offsetof(BytecodeHeader, intrinsic_offset));
  size_t siteOffset = read64(fixture.bytecode.data() +
                             offsetof(BytecodeHeader, site_offset));
  // Keep the well-formed function and replace its intrinsic with the
  // zero-operand user-task ABI. This fixture's database has no user tasks.
  put32(fixture.bytecode, intrinsicOffset + offsetof(IntrinsicSignature, id),
        TALOS_RT_INTRINSIC_V1_VPI_USER_SYSTEM_TASK);
  put32(fixture.bytecode,
        intrinsicOffset + offsetof(IntrinsicSignature, inputCount), 0);
  put32(fixture.bytecode,
        intrinsicOffset + offsetof(IntrinsicSignature, outputCount), 0);
  put32(fixture.bytecode, intrinsicOffset + offsetof(IntrinsicSignature, flags),
        0);
  put32(fixture.bytecode, siteOffset + offsetof(IntrinsicSite, inputCount), 0);
  put32(fixture.bytecode, siteOffset + offsetof(IntrinsicSite, outputCount), 0);
  put64(fixture.bytecode, offsetof(BytecodeHeader, checksum),
        imageChecksum(fixture.bytecode));
  fixture.execution.bytecode = fixture.bytecode.data();
  fixture.execution.bytecode_size = fixture.bytecode.size();
  fixture.execution.checksum = imageChecksum(fixture.bytecode);
  EXPECT_EQ(talos_rt_validate_design_bytecode(fixture.entry, nullptr, nullptr,
                                              nullptr),
            TALOS_RT_INVALID_BYTECODE);
}

TEST(DesignBytecode, RejectsCorruptDynamicScanIntrinsicSignatures) {
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(3);
  constexpr size_t operandOffset = codeOffset + 2 * 32;
  constexpr size_t continuationOffset = operandOffset + 14 * 8;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  auto validate = [](std::vector<uint8_t> bytecode) {
    Fixture fixture;
    put64(bytecode, 32, imageChecksum(bytecode));
    fixture.bytecode = std::move(bytecode);
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    uint64_t scratchSize = 0;
    uint64_t scratchAlignment = 0;
    return talos_rt_validate_design_bytecode(fixture.entry, nullptr,
                                             &scratchSize, &scratchAlignment);
  };
  std::array<uint32_t, 3> ids{{
      TALOS_RT_INTRINSIC_V1_STRING_SCAN_DYNAMIC,
      TALOS_RT_INTRINSIC_V1_FILE_SCAN_DYNAMIC,
      TALOS_RT_INTRINSIC_V1_SCAN_DYNAMIC_VALIDATE,
  }};
  for (uint32_t id : ids) {
    std::vector<uint8_t> valid = makeDynamicScanIntrinsicBytecode(id);
    EXPECT_EQ(validate(valid), TALOS_RT_OK) << id;

    std::vector<uint8_t> arity = valid;
    put32(arity, intrinsicOffset + 4, 1);
    EXPECT_EQ(validate(std::move(arity)), TALOS_RT_INVALID_BYTECODE) << id;

    std::vector<uint8_t> flags = valid;
    put32(flags, intrinsicOffset + 12, 1);
    EXPECT_EQ(validate(std::move(flags)), TALOS_RT_INVALID_BYTECODE) << id;

    std::vector<uint8_t> stringKind = valid;
    stringKind[shapeAt(valid, 0)] = TALOS_RT_DBREG_BITS;
    EXPECT_EQ(validate(std::move(stringKind)), TALOS_RT_INVALID_BYTECODE) << id;

    std::vector<uint8_t> scalarKind = valid;
    scalarKind[shapeAt(valid, 1)] = TALOS_RT_DBREG_STRING;
    EXPECT_EQ(validate(std::move(scalarKind)), TALOS_RT_INVALID_BYTECODE) << id;
  }
}

TEST(DesignBytecode, MalformedIntrinsicSitesNeverReachTheirHandler) {
  // Two-tier B5: invokeIntrinsic does not re-validate its site; every path that
  // runs a function validates its code first. A context validates its own
  // image's functions on first execution, and another descriptor's image is
  // validated whole, so a site whose arity disagrees with its signature fails
  // as invalid bytecode either way.
  constexpr size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
  constexpr size_t layoutOffset = functionOffset + 96;
  constexpr size_t codeOffset = layoutOffset + layoutTableSize(3);
  constexpr size_t operandOffset = codeOffset + 2 * 32;
  constexpr size_t continuationOffset = operandOffset + 14 * 8;
  constexpr size_t intrinsicOffset = continuationOffset + 24;
  std::vector<uint8_t> bytecode = makeDynamicScanIntrinsicBytecode(
      TALOS_RT_INTRINSIC_V1_STRING_SCAN_DYNAMIC);
  put32(bytecode, intrinsicOffset + 4, 1);
  put64(bytecode, 32, imageChecksum(bytecode));
  std::vector<uint8_t> copy = bytecode;
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             TALOS_RT_EXECUTION_HAS_BYTECODE,
                                             0,
                                             bytecode.data(),
                                             bytecode.size(),
                                             nullptr,
                                             0,
                                             1,
                                             imageChecksum(bytecode),
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  talos_rt_execution_descriptor_v1 other = execution;
  other.bytecode = copy.data();
  talos_rt_context *context = nullptr;
  if (talos_rt_v1_context_create_for_design(&execution, &context) !=
      TALOS_RT_OK) {
    SUCCEED() << "rejected at context creation";
    return;
  }
  for (const talos_rt_execution_descriptor_v1 *descriptor :
       {&execution, &other}) {
    std::array<uint64_t, 64> frame{};
    talos_rt_fragment_action_v1 action{};
    talos_rt_design_bytecode_entry_v1 entry{descriptor, 0, 0};
    EXPECT_EQ(talos_rt_execute_design_bytecode(entry, context, frame.data(),
                                               sizeof(frame), 0, sizeof(frame),
                                               0, 0, &action),
              TALOS_RT_INVALID_BYTECODE);
  }
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, RejectsTruncatedCoverageClockEventOperandsAtExecution) {
  using namespace talos::designbytecode;
  constexpr uint32_t inputCount = 5;
  constexpr size_t layoutOffset = 0;
  constexpr size_t intrinsicOffset = layoutTableSize(inputCount);
  constexpr size_t siteOffset = intrinsicOffset + 16;
  constexpr size_t operandOffset = siteOffset + 16;
  std::vector<uint8_t> bytes(operandOffset + inputCount * 8, 0);
  for (uint32_t index = 0; index != inputCount; ++index) {
    putLayout(bytes, layoutOffset, inputCount, index, TALOS_RT_DBREG_BITS, 64,
              uint64_t{index} * 8, 8);
    put32(bytes, operandOffset + uint64_t{index} * 8 + 4, index);
  }
  put32(bytes, intrinsicOffset,
        TALOS_RT_INTRINSIC_V1_COVERGROUP_CLOCK_EVENT_REGISTER);
  put32(bytes, intrinsicOffset + 4, inputCount);
  put32(bytes, siteOffset + 8, inputCount);

  Image image{};
  image.data = bytes.data();
  image.size = bytes.size();
  image.layouts = layoutOffset;
  image.layoutCount = inputCount;
  image.shapes = layoutOffset + uint64_t{inputCount} * 8;
  image.shapeCount = inputCount;
  image.intrinsics = intrinsicOffset;
  image.intrinsicCount = 1;
  image.sites = siteOffset;
  image.siteCount = 1;
  image.operands = operandOffset;
  image.operandCount = inputCount;
  Function function{};
  function.layoutCount = inputCount;
  std::array<uint64_t, inputCount> data{{1, 0, 0, 1, 0}};
  Frame frame{function, 0, reinterpret_cast<uint8_t *>(data.data()), 0};
  EXPECT_EQ(invokeIntrinsic(image, frame, nullptr, 0),
            TALOS_RT_INVALID_BYTECODE);
}

TEST(DesignBytecode, RejectsMalformedEventSnapshotOperands) {
  using namespace talos::designbytecode;
  // IEEE 1801-2018 6.50: a complete event inventory ends with exactly the
  // advertised target triples. Malformed bytecode must fail before retaining
  // any state. The valid control reaches the process-owner lifecycle check.
  constexpr uint32_t registerCount = 17;
  constexpr size_t intrinsicOffset = layoutTableSize(registerCount);
  constexpr size_t siteOffset = intrinsicOffset + 16;
  constexpr size_t operandOffset = siteOffset + 16;
  std::vector<uint8_t> bytes(operandOffset + registerCount * 8, 0);
  for (uint32_t index = 0; index != registerCount; ++index) {
    putLayout(bytes, 0, registerCount, index, TALOS_RT_DBREG_BITS,
              index == 12 ? 1 : 64, uint64_t{index} * 8, 8);
    put32(bytes, operandOffset + uint64_t{index} * 8 + 4, index);
  }
  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_EVENT_SNAPSHOT_REGISTER);
  auto arity = [&](uint32_t inputs, uint32_t outputs = 0) {
    put32(bytes, intrinsicOffset + 4, inputs);
    put32(bytes, intrinsicOffset + 8, outputs);
    put32(bytes, siteOffset + 8, inputs);
    put32(bytes, siteOffset + 12, outputs);
  };
  arity(16);
  Image image{};
  image.data = bytes.data();
  image.size = bytes.size();
  image.layouts = 0;
  image.layoutCount = registerCount;
  image.shapes = 0 + uint64_t{registerCount} * 8;
  image.shapeCount = registerCount;
  image.intrinsics = intrinsicOffset;
  image.intrinsicCount = 1;
  image.sites = siteOffset;
  image.siteCount = 1;
  image.operands = operandOffset;
  image.operandCount = registerCount;
  Function function{};
  function.layoutCount = registerCount;
  std::array<uint64_t, registerCount> data{
      {1, 0, 1, 2, 0, // clauses, iff, targets, sampler, captures
       1, 0, 0, 1, 0, // primary metadata
       TALOS_RT_WAIT_EDGE_POSEDGE, UINT32_MAX, 0, // edge, iff index, initial
       0, 1, 0, 0}}; // target handle, width, flags, extra
  Frame frame{function, 0, reinterpret_cast<uint8_t *>(data.data()), 0};
  std::array<talos_rt_observer_descriptor_v1, 2> observers{};
  observers[0].code_unit_id = 1;
  observers[1].code_unit_id = 2;
  observers[0].result_width = observers[1].result_width = 1;
  talos_rt_execution_descriptor_v1 execution{};
  execution.observers = observers.data();
  execution.observer_count = observers.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create(&context), TALOS_RT_OK);
  context->execution = &execution;
  EXPECT_EQ(invokeIntrinsic(image, frame, context, 0),
            TALOS_RT_INVALID_LIFECYCLE);
  for (uint64_t count :
       {UINT64_C(0), uint64_t{UINT32_MAX}, uint64_t{UINT32_MAX} + 1}) {
    data[2] = count;
    EXPECT_EQ(invokeIntrinsic(image, frame, context, 0),
              TALOS_RT_INVALID_BYTECODE)
        << count;
  }
  data[2] = 1;
  for (uint32_t inputs : {15u, 17u}) {
    arity(inputs);
    EXPECT_EQ(invokeIntrinsic(image, frame, context, 0),
              TALOS_RT_INVALID_BYTECODE)
        << inputs;
  }
  arity(16);
  for (uint64_t width : {UINT64_C(0), uint64_t{UINT32_MAX} + 1}) {
    data[14] = width;
    EXPECT_EQ(invokeIntrinsic(image, frame, context, 0),
              TALOS_RT_INVALID_BYTECODE)
        << width;
  }
  data[14] = 1;
  data[15] = uint64_t{UINT32_MAX} + 1;
  EXPECT_EQ(invokeIntrinsic(image, frame, context, 0),
            TALOS_RT_INVALID_BYTECODE);

  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_EVENT_SNAPSHOT_MASK);
  arity(0, 1);
  EXPECT_TRUE(validIntrinsic(image, function, 0));
  uint64_t mask = 0;
  EXPECT_EQ(talos_rt_v1_event_snapshot_mask(context, &mask),
            TALOS_RT_INVALID_LIFECYCLE);
  EXPECT_EQ(invokeIntrinsic(image, frame, context, 0),
            TALOS_RT_INVALID_LIFECYCLE);
  put32(bytes, registerCount * 8 + 4, 32);
  EXPECT_FALSE(validIntrinsic(image, function, 0));
  put32(bytes, registerCount * 8 + 4, 64);
  arity(1, 1);
  EXPECT_FALSE(validIntrinsic(image, function, 0));

  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_EVENT_SNAPSHOT_FLUSH);
  arity(0);
  EXPECT_EQ(invokeIntrinsic(image, frame, context, 0), TALOS_RT_OK);
  arity(0, 1);
  EXPECT_FALSE(validIntrinsic(image, function, 0));
  arity(1);
  EXPECT_FALSE(validIntrinsic(image, function, 0));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, ValidatesContainerCreatePatternSignature) {
  constexpr uint64_t layoutOffset = 0;
  constexpr uint64_t intrinsicOffset = layoutTableSize(12);
  constexpr uint64_t siteOffset = intrinsicOffset + 16;
  constexpr uint64_t operandOffset = siteOffset + 16;
  std::vector<uint8_t> bytes(operandOffset + 12 * 8, 0);
  auto layout = [&](uint32_t index, uint8_t kind, uint32_t width = 0) {
    putLayout(bytes, layoutOffset, 12, index, kind, width, 0, 0);
  };
  for (uint32_t index = 0; index != 7; ++index)
    layout(index, TALOS_RT_DBREG_BITS, 64);
  layout(7, TALOS_RT_DBREG_BYTES);
  layout(8, TALOS_RT_DBREG_BYTES);
  layout(9, TALOS_RT_DBREG_BITS, 64);
  layout(10, TALOS_RT_DBREG_BITS, 64);
  layout(11, TALOS_RT_DBREG_MANAGED);
  put32(bytes, intrinsicOffset, TALOS_RT_INTRINSIC_V1_CONTAINER_CREATE);
  put32(bytes, intrinsicOffset + 4, 11);
  put32(bytes, intrinsicOffset + 8, 1);
  put32(bytes, siteOffset + 8, 11);
  put32(bytes, siteOffset + 12, 1);
  for (uint32_t index = 0; index != 11; ++index)
    put32(bytes, operandOffset + uint64_t{index} * 8 + 4, index);
  put32(bytes, operandOffset + 11 * 8, 11);

  talos::designbytecode::Image image{};
  image.data = bytes.data();
  image.size = bytes.size();
  image.layouts = layoutOffset;
  image.layoutCount = 12;
  image.shapes = layoutOffset + 12 * 8;
  image.shapeCount = 12;
  image.intrinsics = intrinsicOffset;
  image.intrinsicCount = 1;
  image.sites = siteOffset;
  image.siteCount = 1;
  image.operands = operandOffset;
  image.operandCount = 12;
  talos::designbytecode::Function function{};
  function.layoutCount = 12;

  EXPECT_TRUE(talos::designbytecode::validIntrinsic(image, function, 0));
  bytes[layoutOffset + 12 * 8 + 8 * 24] = TALOS_RT_DBREG_BITS;
  EXPECT_FALSE(talos::designbytecode::validIntrinsic(image, function, 0));
}

TEST(DesignBytecode, ValidatesManagedAggregateExtractionBounds) {
  auto validate = [](uint64_t bitOffset) {
    Fixture fixture;
    fixture.bytecode =
        makeComparisonBytecode(TALOS_RT_DBREG_MANAGED, TALOS_RT_DB_CMP_EQ);
    size_t functionOffset = TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE;
    size_t codeOffset = get64(fixture.bytecode, 72);
    size_t source = shapeAt(fixture.bytecode, 0);
    size_t result = shapeAt(fixture.bytecode, 2);
    fixture.bytecode[source] = TALOS_RT_DBREG_BITS;
    put32(fixture.bytecode, source + 4, 128);
    put64(fixture.bytecode, source + 8, 16);
    fixture.bytecode[result] = TALOS_RT_DBREG_MANAGED;
    put32(fixture.bytecode, result + 4, 64);
    put64(fixture.bytecode, result + 8, 8);
    put32(fixture.bytecode, functionOffset + 48, 2);
    instruction(fixture.bytecode, codeOffset, 0, TALOS_RT_DB_EXTRACT,
                TALOS_RT_DB_AGGREGATE_MANAGED, 2, 0, UINT32_MAX, 0, 0,
                bitOffset);
    put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
    fixture.execution.bytecode = fixture.bytecode.data();
    fixture.execution.bytecode_size = fixture.bytecode.size();
    fixture.execution.checksum = imageChecksum(fixture.bytecode);
    uint64_t scratchSize = 0;
    uint64_t scratchAlignment = 0;
    return talos_rt_validate_design_bytecode(fixture.entry, nullptr,
                                             &scratchSize, &scratchAlignment);
  };

  EXPECT_EQ(validate(64), TALOS_RT_OK);
  EXPECT_EQ(validate(1), TALOS_RT_INVALID_BYTECODE);
  EXPECT_EQ(validate(128), TALOS_RT_INVALID_BYTECODE);
}

TEST(DesignBytecode, ContextTrustIsLimitedToItsValidatedExecutionImage) {
  Fixture trusted;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&trusted.execution, &context),
            TALOS_RT_OK);
  std::array<uint8_t, 32> frame{};
  talos_rt_fragment_action_v1 action{};

  Fixture untrusted;
  untrusted.bytecode[0] ^= 1;
  EXPECT_EQ(talos_rt_execute_design_bytecode(untrusted.entry, context,
                                             frame.data(), frame.size(), 0,
                                             frame.size(), 0, 0, &action),
            TALOS_RT_INVALID_BYTECODE);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignBytecode, NativeAndBytecodeShareCanonicalDesignState) {
  Fixture fixture;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 object{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &fixture.execution,
                reinterpret_cast<const uint8_t *>("top.value"), 9, &object),
            TALOS_RT_OK);

  std::array<uint8_t, 9> nativeValue{
      {0xf0, 0xde, 0xbc, 0x9a, 0x78, 0x56, 0x34, 0x12, 0x01}};
  std::array<uint8_t, 9> nativeUnknown{{0x30}};
  std::array<uint8_t, 9> nativeGlobalValue{};
  std::array<uint8_t, 9> nativeGlobalUnknown{};
  uint8_t changed = 0;
  ASSERT_EQ(talos_rt_v1_native_state_store_plane(
                context, nativeGlobalValue.data(), 65, 0, 65, 0,
                nativeValue.data(), &changed),
            TALOS_RT_OK);
  EXPECT_EQ(changed, 1);
  ASSERT_EQ(talos_rt_v1_native_state_store_plane(
                context, nativeGlobalUnknown.data(), 65, 0, 65, 1,
                nativeUnknown.data(), &changed),
            TALOS_RT_OK);

  std::array<uint64_t, 2> value{}, unknown{};
  ASSERT_EQ(talos_rt_v1_design_read(context, object, value.data(),
                                    unknown.data(), 65),
            TALOS_RT_OK);
  EXPECT_EQ(value[0], UINT64_C(0x123456789abcdef0));
  EXPECT_EQ(value[1], 1u);
  EXPECT_EQ(unknown[0], UINT64_C(0x30));

  value = {UINT64_C(0x0fedcba987654321), 0};
  unknown = {UINT64_C(0x0c), 1};
  ASSERT_EQ(talos_rt_v1_design_write(context, object, value.data(),
                                     unknown.data(), 65),
            TALOS_RT_OK);
  std::array<uint8_t, 9> loadedValue{}, loadedUnknown{};
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(context,
                                                nativeGlobalValue.data(), 65, 0,
                                                65, 0, 0, loadedValue.data()),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_load_plane(
                context, nativeGlobalUnknown.data(), 65, 0, 65, 1, 0,
                loadedUnknown.data()),
            TALOS_RT_OK);
  EXPECT_EQ(loadedValue[0], 0x21);
  EXPECT_EQ(loadedValue[7], 0x0f);
  EXPECT_EQ(loadedValue[8], 0x00);
  EXPECT_EQ(loadedUnknown[0], 0x0c);
  EXPECT_EQ(loadedUnknown[8], 0x01);

  std::array<uint8_t, 1> nbaValue{{0x5a}}, nbaUnknown{{0xa0}};
  ASSERT_EQ(talos_rt_v1_scheduler_nba(context, nativeGlobalValue.data(),
                                      nativeGlobalUnknown.data(), 65, 0, 8, 0,
                                      nbaValue.data(), nbaUnknown.data()),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_design_read(context, object, value.data(),
                                    unknown.data(), 65),
            TALOS_RT_OK);
  EXPECT_EQ(value[0] & UINT64_C(0xff), UINT64_C(0x5a));
  EXPECT_EQ(unknown[0] & UINT64_C(0xff), UINT64_C(0xa0));
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, TraversesLooksUpAndAccessesLiveState) {
  Fixture fixture;
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
  talos_rt_design_cursor_v1 root{}, object{}, found{};
  ASSERT_EQ(talos_rt_v1_design_root(&fixture.execution, &root), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_design_child(&fixture.execution, root, &object),
            TALOS_RT_OK);
  constexpr std::string_view name = "top.value";
  ASSERT_EQ(
      talos_rt_v1_design_lookup(&fixture.execution,
                                reinterpret_cast<const uint8_t *>(name.data()),
                                name.size(), &found),
      TALOS_RT_OK);
  EXPECT_EQ(found.offset, object.offset);
  talos_rt_design_info_v1 info{};
  ASSERT_EQ(talos_rt_v1_design_info(&fixture.execution, found, &info),
            TALOS_RT_OK);
  EXPECT_EQ(info.kind, TALOS_RT_DESIGN_RECORD_STORAGE);
  EXPECT_EQ(info.handle.kind, TALOS_RT_DESCRIPTOR_STORAGE);
  EXPECT_EQ(info.handle.id, 7u);
  EXPECT_EQ(info.bit_width, 65u);
  talos_rt_design_cursor_v1 indexed{};
  ASSERT_EQ(talos_rt_v1_design_child_at(&fixture.execution, root, 0, &indexed),
            TALOS_RT_OK);
  EXPECT_EQ(indexed.offset, object.offset);
  EXPECT_EQ(talos_rt_v1_design_child_at(&fixture.execution, root, 1, &indexed),
            TALOS_RT_EOF);
  talos_rt_design_type_info_v1 typeInfo{};
  ASSERT_EQ(talos_rt_v1_design_type_info(&fixture.execution, {info.type_offset},
                                         &typeInfo),
            TALOS_RT_OK);
  EXPECT_EQ(typeInfo.kind, TALOS_RT_DESIGN_TYPE_SCALAR);
  EXPECT_EQ(typeInfo.flags,
            TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED);
  EXPECT_EQ(typeInfo.bit_width, 65u);
  EXPECT_EQ(typeInfo.range_left, 64);
  EXPECT_EQ(typeInfo.range_right, 0);
  EXPECT_EQ(talos_rt_v1_design_type_child(&fixture.execution,
                                          {info.type_offset}, 0, &indexed),
            TALOS_RT_EOF);
  const uint8_t *typeName = nullptr;
  uint64_t typeNameSize = 0;
  ASSERT_EQ(talos_rt_v1_design_name(&fixture.execution, {info.type_offset},
                                    &typeName, &typeNameSize),
            TALOS_RT_OK);
  EXPECT_EQ(
      std::string_view(reinterpret_cast<const char *>(typeName), typeNameSize),
      "logic");

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  std::array<uint64_t, 2> value{{UINT64_C(0x123456789abcdef0), 1}};
  std::array<uint64_t, 2> unknown{{UINT64_C(0x30), 0}};
  ASSERT_EQ(talos_rt_v1_design_write(context, found, value.data(),
                                     unknown.data(), 65),
            TALOS_RT_OK);
  std::array<uint64_t, 2> readValue{}, readUnknown{};
  ASSERT_EQ(talos_rt_v1_design_read(context, found, readValue.data(),
                                    readUnknown.data(), 65),
            TALOS_RT_OK);
  EXPECT_EQ(readValue, value);
  EXPECT_EQ(readUnknown, unknown);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, ForeignPackedWritesFlushEventSnapshotsBeforeReturning) {
  // IEEE 1801-2018 6.50 / IEEE 1800-2023 38.34: a foreign write is a
  // complete publication, just like a language store. Cover both packed
  // accessState paths and the separate continuous-storage release path.
  for (uint32_t mode : {1, 65, 0, 66, 67}) {
    SCOPED_TRACE(mode);
    bool pass = mode == 67;
    bool net = mode == 0 || mode == 66 || pass;
    uint32_t width = net ? 65 : mode;
    Fixture fixture;
    if (width == 1)
      fixture.database =
          makeVPIShapeDatabase(VPIShapeType::BasicScalar, vpiReg);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    if (net) {
      fixture.bytecode =
          pass ? makeConnectedDriverBytecode() : makeDriverBytecode();
      if (pass) {
        auto connection = get64(fixture.bytecode, 184);
        fixture.bytecode[connection + 26] = 8; // Nonresistive tran.
        put32(fixture.bytecode, connection + 28, 1);
        auto states = get64(fixture.bytecode, 168);
        put32(fixture.bytecode, states + 2 * 32 + 4, driverFlags(3, 3));
      }
      put32(fixture.database, 240,
            designRecordKind(TALOS_RT_DESIGN_RECORD_NET, vpiNet));
      put64(fixture.database, 32, imageChecksum(fixture.database));
      put64(fixture.bytecode, 32, imageChecksum(fixture.bytecode));
      fixture.execution.bytecode = fixture.bytecode.data();
      fixture.execution.bytecode_size = fixture.bytecode.size();
      fixture.execution.checksum = imageChecksum(fixture.bytecode);
    }
    fixture.execution.state_bit_count = 512;
    talos_rt_observer_capture_abi_v1 primaryABI{
        TALOS_RT_OBSERVER_CAPTURE_STORAGE, 1};
    talos_rt_observer_capture_abi_v1 samplerABI{
        TALOS_RT_OBSERVER_CAPTURE_STORAGE, width};
    talos_rt_observer_capture_abi_v1 coverageABI{
        TALOS_RT_OBSERVER_CAPTURE_COVERGROUP, 64};
    const talos_rt_observer_descriptor_v1 observers[] = {
        {1, &primaryABI, 1, 1, TALOS_RT_OBSERVER_FOUR_STATE,
         TALOS_RT_OBSERVER_NO_BYTECODE,
         +[](talos_rt_context *context, const uint64_t *captures, uint32_t,
             uint64_t *value, uint64_t *unknown, uint32_t) {
           bool v = false, u = false;
           if (!talos_rt_read_signal_bit_unlocked(context, captures[0], 0, v, u,
                                                  false))
             return TALOS_RT_INVALID_HANDLE;
           *value = v;
           *unknown = u;
           return TALOS_RT_OK;
         },
         0},
        {2, &samplerABI, 1, width, TALOS_RT_OBSERVER_FOUR_STATE,
         TALOS_RT_OBSERVER_NO_BYTECODE,
         +[](talos_rt_context *context, const uint64_t *captures, uint32_t,
             uint64_t *value, uint64_t *unknown, uint32_t limbs) {
           uint32_t width = context->execution->observers[1].result_width;
           if (limbs != (width + 63) / 64)
             return TALOS_RT_INVALID_ARGUMENT;
           for (uint32_t bit = 0; bit != width; ++bit) {
             bool v = false, u = false;
             if (!talos_rt_read_signal_bit_unlocked(context, captures[0], bit,
                                                    v, u, false))
               return TALOS_RT_INVALID_HANDLE;
             value[bit / 64] |= uint64_t{v} << (bit % 64);
             unknown[bit / 64] |= uint64_t{u} << (bit % 64);
           }
           return TALOS_RT_OK;
         },
         0},
        {3, &coverageABI, 1, 1, 0, TALOS_RT_OBSERVER_NO_BYTECODE,
         +[](talos_rt_context *context, const uint64_t *captures, uint32_t,
             uint64_t *value, uint64_t *unknown, uint32_t) {
           auto *probe = reinterpret_cast<VPIDestroyProbe *>(captures[0]);
           talos_rt_v1_context_destroy(context);
           probe->destroyReturned = true;
           s_vpi_vlog_info info{};
           probe->vpiRemainedUsable = vpi_get_vlog_info(&info) == 1;
           *value = 1;
           *unknown = 0;
           return TALOS_RT_OK;
         },
         0},
    };
    fixture.execution.observers = observers;
    fixture.execution.observer_count = 3;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    std::fill(context->stateValue.begin(), context->stateValue.end(), 0);
    std::fill(context->stateUnknown.begin(), context->stateUnknown.end(), 0);
    ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 99, 256, width),
              TALOS_RT_OK);
    talos_rt_process_instance_v1 owner{};
    owner.descriptor = &fixture.descriptor;
    owner.context = context;
    owner.tier = TALOS_RT_TIER_NATIVE;
    context->scheduledProcesses.emplace_back();
    context->scheduledProcesses.back().instance = &owner;
    context->scheduledProcesses.back().token = 1;
    context->scheduledProcesses.back().started = true;
    context->scheduledProcessIndices.emplace(1, 0);
    context->activeNativeProcess = &owner;
    context->activeLogicalProcessToken =
        TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | 1;
    struct EventPlan {
      talos_rt_computed_wait_record_v1 header;
      talos_rt_computed_observer_v1 observer;
      talos_rt_computed_capture_v1 capture;
      talos_rt_computed_dependency_v1 dependency;
      talos_rt_computed_clause_v1 clause;
      uint64_t previous[2];
    } plan{};
    plan.header = {TALOS_RT_VERSION,
                   TALOS_RT_SUSPEND_OBSERVER,
                   TALOS_RT_COMPUTED_WAIT_INTERLEAVED,
                   1,
                   1,
                   1,
                   1,
                   1,
                   offsetof(EventPlan, observer),
                   offsetof(EventPlan, capture),
                   offsetof(EventPlan, dependency),
                   offsetof(EventPlan, clause),
                   offsetof(EventPlan, previous),
                   0,
                   sizeof(plan),
                   0};
    plan.observer = {1, 0, 1, 0, 1, offsetof(EventPlan, previous), 0};
    plan.dependency = {0, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL, 1};
    plan.clause = {0, TALOS_RT_OBSERVER_CONDITION_NONE,
                   TALOS_RT_WAIT_EDGE_CHANGE, 0};
    if (pass) {
      ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 98, 65, 65),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 100, 384, 65),
                TALOS_RT_OK);
    }
    talos_rt_computed_capture_v1 capture{pass ? 65u : 0u, 0, 0, 0};
    talos_rt_event_snapshot_target_v1 target{
        talos_rt_v1_native_state_static_handle(99), width, 1};
    ASSERT_EQ(talos_rt_v1_event_snapshot_register(context, &plan.header,
                                                  sizeof(plan), 2, &capture, 1,
                                                  &target, 1),
              TALOS_RT_OK);
    if (pass) {
      EventPlan remotePlan = plan;
      remotePlan.capture.stable_id = 65;
      remotePlan.dependency.stable_id = 65;
      context->scheduledProcesses.emplace_back();
      context->scheduledProcesses.back().instance = &owner;
      context->scheduledProcesses.back().token = 2;
      context->scheduledProcesses.back().started = true;
      context->scheduledProcessIndices.emplace(2, 1);
      context->activeLogicalProcessToken =
          TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | 2;
      talos_rt_computed_capture_v1 remoteCapture{};
      talos_rt_event_snapshot_target_v1 remoteTarget{
          talos_rt_v1_native_state_static_handle(100), 65, 1};
      ASSERT_EQ(talos_rt_v1_event_snapshot_register(
                    context, &remotePlan.header, sizeof(remotePlan), 2,
                    &remoteCapture, 1, &remoteTarget, 1),
                TALOS_RT_OK);
    }
    context->activeNativeProcess = nullptr;
    context->activeLogicalProcessToken = 0;
    talos_rt_design_cursor_v1 object{};
    constexpr std::string_view name = "top.value";
    ASSERT_EQ(talos_rt_v1_design_lookup(
                  &fixture.execution,
                  reinterpret_cast<const uint8_t *>(name.data()), name.size(),
                  &object),
              TALOS_RT_OK);
    const std::array<uint64_t, 2> one{1, 1}, zero{};
    auto check = [&](bool high, bool released = false) {
      ASSERT_TRUE(context->exactEvents);
      EXPECT_TRUE(context->exactEvents->snapshots.empty());
      EXPECT_EQ(uint64_t(context->stateValue[4]), high ? 1u : 0u);
      EXPECT_EQ(uint64_t(context->stateUnknown[4]), 0u);
      if (width == 65) {
        EXPECT_EQ(uint64_t(context->stateValue[5]) & 1, high ? 1u : 0u);
        EXPECT_EQ(uint64_t(context->stateUnknown[5]) & 1,
                  (released && !net) ? 1u : 0u);
      }
    };
    if (!net) {
      ASSERT_EQ(talos_rt_v1_design_write(context, object, one.data(),
                                         zero.data(), width),
                TALOS_RT_OK);
      check(true);
      ASSERT_EQ(talos_rt_v1_design_write(context, object, zero.data(),
                                         zero.data(), width),
                TALOS_RT_OK);
      check(false);
    }
    context->continuousMask.assign(8, 0);
    context->continuousValue.assign(8, 0);
    context->continuousUnknown.assign(8, 0);
    context->continuousMask[0] = width == 1 ? 1 : UINT64_MAX;
    if (width == 65) {
      context->continuousMask[1] = 1;
      context->continuousUnknown[1] = 1;
    }
    ASSERT_EQ(talos_rt_v1_design_force(context, object, one.data(), zero.data(),
                                       width),
              TALOS_RT_OK);
    check(!pass);
    if (pass) {
      EXPECT_EQ(uint64_t(context->stateValue[6]), 1u);
      EXPECT_EQ(uint64_t(context->stateValue[7]) & 1, 1u);
    }
    ASSERT_EQ(talos_rt_v1_design_release(context, object), TALOS_RT_OK);
    check(false, true);
    if (pass) {
      EXPECT_EQ(uint64_t(context->stateValue[6]), 0u);
      EXPECT_EQ(uint64_t(context->stateUnknown[6]), 0u);
      talos_rt_unregister_exact_events_unlocked(
          context, TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | UINT64_C(2));
    }
    talos_rt_unregister_exact_events_unlocked(
        context, TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | UINT64_C(1));
    context->scheduledProcesses.clear();
    context->scheduledProcessIndices.clear();
    if (net && !pass) {
      // A net publication callback may request destruction. The public
      // foreign operation must own the context through its post-helper work.
      ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
      if (mode == 66)
        ASSERT_EQ(talos_rt_v1_design_force(context, object, one.data(),
                                           zero.data(), width),
                  TALOS_RT_OK);
      VPIDestroyProbe probe{context};
      talos_rt_process_instance_v1 *callbackOwner = nullptr;
      ASSERT_EQ(talos_rt_v1_process_instance_create(&fixture.descriptor,
                                                    &callbackOwner),
                TALOS_RT_OK);
      callbackOwner->context = context;
      callbackOwner->tier = TALOS_RT_TIER_NATIVE;
      context->scheduledProcesses.emplace_back();
      context->scheduledProcesses.back().instance = callbackOwner;
      context->scheduledProcesses.back().token = 1;
      context->scheduledProcesses.back().started = true;
      context->scheduledProcessIndices.emplace(1, 0);
      context->activeNativeProcess = callbackOwner;
      context->activeLogicalProcessToken =
          TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | 1;
      context->coverage = std::make_unique<CoverageState>();
      auto probeID = reinterpret_cast<uint64_t>(&probe);
      context->coverage->instances.emplace(probeID,
                                           FunctionalCoverageInstanceState{});
      talos_rt_computed_capture_v1 destroyCapture{probeID, 0, 0, 0};
      plan.previous[0] = mode == 66 ? 1 : 0;
      ASSERT_EQ(
          talos_rt_v1_covergroup_clock_event_register(
              context, &plan.header, sizeof(plan), 0, 3, &destroyCapture, 1),
          TALOS_RT_OK);
      context->activeNativeProcess = nullptr;
      context->activeLogicalProcessToken = 0;
      if (mode == 66)
        EXPECT_EQ(talos_rt_v1_design_release(context, object), TALOS_RT_OK);
      else
        EXPECT_EQ(talos_rt_v1_design_force(context, object, one.data(),
                                           zero.data(), width),
                  TALOS_RT_OK);
      EXPECT_TRUE(probe.destroyReturned);
      EXPECT_TRUE(probe.vpiRemainedUsable);
      // The outer transaction has destroyed the context and revoked TLS.
      char rootName[] = "$root";
      EXPECT_EQ(vpi_handle_by_name(rootName, nullptr), nullptr);
    } else {
      talos_rt_v1_context_destroy(context);
    }
  }
}

TEST(DesignDatabase, LooksUpPhysicalScopeIDsWithoutAssumingTableOrder) {
  Fixture fixture;
  installStatementDatabase(fixture);
  const uint64_t scopes = get64(fixture.database, 48);
  const uint64_t second = scopes + talos::reflection::ScopeLayout.size;
  put64(fixture.database, scopes + 8, 101);
  put64(fixture.database, second + 8, 7);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_cached_vpi_scope(context, 101, &cursor), TALOS_RT_OK);
  EXPECT_EQ(cursor.offset, scopes);
  ASSERT_EQ(talos_rt_cached_vpi_scope(context, 7, &cursor), TALOS_RT_OK);
  EXPECT_EQ(cursor.offset, second);
  // Zero is a null virtual interface; the process's ID is a different
  // identity namespace and must not resolve as a scope.
  for (uint64_t missing : {UINT64_C(0), UINT64_C(10), UINT64_MAX}) {
    cursor.offset = scopes;
    EXPECT_EQ(talos_rt_cached_vpi_scope(context, missing, &cursor),
              TALOS_RT_EOF);
    EXPECT_EQ(cursor.offset, 0u);
  }
  cursor.offset = scopes;
  EXPECT_EQ(talos_rt_cached_vpi_scope(nullptr, 101, &cursor),
            TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(cursor.offset, 0u);
  EXPECT_EQ(talos_rt_cached_vpi_scope(context, 101, nullptr),
            TALOS_RT_INVALID_ARGUMENT);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, ValidatedCacheTracksContextLifetime) {
  Fixture fixture;
  talos_rt_context *first = nullptr;
  talos_rt_context *second = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &first),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &second),
            TALOS_RT_OK);

  constexpr std::string_view name = "top.value";
  talos_rt_design_cursor_v1 found{};
  ASSERT_EQ(
      talos_rt_v1_design_lookup(&fixture.execution,
                                reinterpret_cast<const uint8_t *>(name.data()),
                                name.size(), &found),
      TALOS_RT_OK);

  talos_rt_v1_context_destroy(first);
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
  talos_rt_v1_context_destroy(second);

  // The final context must remove the registered view. A subsequent checked
  // call must inspect the image rather than accepting stale validated state.
  fixture.database[224 + 16] ^= 1;
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(DesignDatabase, RejectsCorruptedEmbeddedFullVPIImage) {
  Fixture fixture;
  const uint64_t validatedChecksum = imageChecksum(fixture.database);
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);

  fixture.database.back() ^= 1;
  talos_rt_context *context = nullptr;
  EXPECT_EQ(talos_rt_v1_context_create_embedded_design(
                &fixture.execution, &context, validatedChecksum,
                fixture.execution.state_bit_count, false),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(context, nullptr);
  talos_rt_v1_context_destroy(context);

  // Even a valid replacement with its own checksum differs from the bytes
  // the compiler certified.
  auto replacement = makeDatabase(/*writable=*/true, /*withSource=*/false);
  fixture.execution.design_database = replacement.data();
  fixture.execution.design_database_size = replacement.size();
  ASSERT_NE(imageChecksum(replacement), validatedChecksum);
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_context_create_embedded_design(
                &fixture.execution, &context, validatedChecksum,
                fixture.execution.state_bit_count, false),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(context, nullptr);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, UsesCompilerValidationForEmbeddedFullVPIImage) {
  using Header = talos_rt_design_database_header_v1;
  Fixture fixture;
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_embedded_design(
                &fixture.execution, &context, imageChecksum(fixture.database),
                fixture.execution.state_bit_count, false),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 root{};
  EXPECT_EQ(talos_rt_v1_design_root(&fixture.execution, &root), TALOS_RT_OK);
  EXPECT_EQ(root.offset,
            get64(fixture.database, offsetof(Header, root_offset)));
  talos_rt_v1_context_destroy(context);

  // Supply a synthetic compiler proof for an image with a bad name-index
  // hash. Only the full validator checks that hash. The host entry must still
  // reject this image, while the embedded entry relies on the compiler check.
  const uint64_t index =
      get64(fixture.database, offsetof(Header, index_offset));
  put64(fixture.database, index, 0);
  const uint64_t checksum = imageChecksum(fixture.database);
  put64(fixture.database, offsetof(Header, checksum), checksum);
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(talos_rt_v1_context_create_embedded_design(
                &fixture.execution, &context, checksum,
                fixture.execution.state_bit_count, false),
            TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, TraversesStableProcessAndFunctionRecords) {
  Fixture fixture;
  fixture.database = makeCodeUnitDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);

  talos_rt_design_cursor_v1 root{}, process{}, function{};
  ASSERT_EQ(talos_rt_v1_design_root(&fixture.execution, &root), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_design_child(&fixture.execution, root, &process),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_design_sibling(&fixture.execution, process, &function),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_design_sibling(&fixture.execution, function, &root),
            TALOS_RT_EOF);

  talos_rt_design_info_v1 info{};
  ASSERT_EQ(talos_rt_v1_design_info(&fixture.execution, process, &info),
            TALOS_RT_OK);
  EXPECT_EQ(info.kind, TALOS_RT_DESIGN_RECORD_PROCESS);
  EXPECT_EQ(info.handle.kind, TALOS_RT_DESCRIPTOR_PROCESS);
  EXPECT_EQ(info.handle.id, 71u);
  EXPECT_EQ(info.type_offset, 0u);
  ASSERT_EQ(talos_rt_v1_design_info(&fixture.execution, function, &info),
            TALOS_RT_OK);
  EXPECT_EQ(info.kind, TALOS_RT_DESIGN_RECORD_FUNCTION);
  EXPECT_EQ(info.handle.kind, TALOS_RT_DESCRIPTOR_FUNCTION);
  EXPECT_EQ(info.handle.id, 72u);

  constexpr std::string_view functionName = "top.fn";
  talos_rt_design_cursor_v1 found{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &fixture.execution,
                reinterpret_cast<const uint8_t *>(functionName.data()),
                functionName.size(), &found),
            TALOS_RT_OK);
  EXPECT_EQ(found.offset, function.offset);

  // Version 1 code-unit records must remain pointer-free and state-free.
  std::vector<uint8_t> malformed = fixture.database;
  put64(malformed, 336 + 48, 432);
  put64(malformed, 32, imageChecksum(malformed));
  fixture.execution.design_database = malformed.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);
  put64(malformed, 336 + 48, 0);
  put32(malformed, 8, 2);
  put64(malformed, 32, imageChecksum(malformed));
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);
  put32(malformed, 8, TALOS_RT_VERSION);
  put32(malformed, 12, 1);
  put64(malformed, 32, imageChecksum(malformed));
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(DesignDatabase, TraversesCompactStaticObjectsWithoutRuntimeState) {
  Fixture fixture;
  fixture.database = makeCompactStaticObjectDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;

  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
  constexpr std::string_view typespecName = "logic";
  talos_rt_design_cursor_v1 enumTypespec{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &fixture.execution,
                reinterpret_cast<const uint8_t *>(typespecName.data()),
                typespecName.size(), &enumTypespec),
            TALOS_RT_OK);

  talos_rt_design_info_v1 info{};
  ASSERT_EQ(talos_rt_v1_design_info(&fixture.execution, enumTypespec, &info),
            TALOS_RT_OK);
  EXPECT_EQ(info.kind, TALOS_RT_DESIGN_RECORD_STATIC_OBJECT);
  EXPECT_EQ(info.capabilities, TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC);
  EXPECT_EQ(info.handle.kind, TALOS_RT_DESCRIPTOR_INVALID);
  EXPECT_EQ(info.handle.id, 0u);
  EXPECT_EQ(info.type_offset, 0u);
  EXPECT_EQ(info.bit_width, 0u);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  uint32_t exactType = 0;
  ASSERT_EQ(talos_rt_cached_vpi_type(context, enumTypespec, &exactType),
            TALOS_RT_OK);
  EXPECT_EQ(exactType, vpiEnumTypespec);

  const uint8_t *name = nullptr;
  uint64_t nameSize = 0;
  ASSERT_EQ(
      talos_rt_cached_design_name(context, enumTypespec, &name, &nameSize),
      TALOS_RT_OK);
  EXPECT_EQ(std::string_view(reinterpret_cast<const char *>(name), nameSize),
            typespecName);

  const uint8_t *file = nullptr;
  uint64_t fileSize = 0;
  uint32_t line = 0, column = 0;
  ASSERT_EQ(talos_rt_cached_design_source(context, enumTypespec, &file,
                                          &fileSize, &line, &column),
            TALOS_RT_OK);
  EXPECT_EQ(std::string_view(reinterpret_cast<const char *>(file), fileSize),
            "test.sv");
  EXPECT_EQ(line, 11u);
  EXPECT_EQ(column, 3u);

  talos_rt_design_cursor_v1 parent{};
  ASSERT_EQ(talos_rt_cached_design_parent(context, enumTypespec, &parent),
            TALOS_RT_OK);
  EXPECT_EQ(parent.offset, 176u);

  VPIRelationRange range{};
  ASSERT_EQ(talos_rt_cached_vpi_relation_range(context, enumTypespec,
                                               vpiBaseTypespec, false, &range),
            TALOS_RT_OK);
  ASSERT_EQ(range.count, 1u);
  talos_rt_design_cursor_v1 baseTypespec{};
  bool statement = true;
  ASSERT_EQ(talos_rt_cached_vpi_relation_target(
                context, range.first, &baseTypespec, &exactType, &statement),
            TALOS_RT_OK);
  EXPECT_EQ(exactType, vpiIntTypespec);
  EXPECT_FALSE(statement);
  ASSERT_EQ(
      talos_rt_cached_design_name(context, baseTypespec, &name, &nameSize),
      TALOS_RT_OK);
  EXPECT_EQ(name, nullptr);
  EXPECT_EQ(nameSize, 0u);

  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char mutableName[] = "logic";
  vpiHandle enumTypespecHandle = vpi_handle_by_name(mutableName, nullptr);
  ASSERT_NE(enumTypespecHandle, nullptr);
  EXPECT_EQ(vpi_get(vpiType, enumTypespecHandle), vpiEnumTypespec);
  EXPECT_STREQ(vpi_get_str(vpiName, enumTypespecHandle), "logic");
  vpiHandle baseTypespecHandle =
      vpi_handle(vpiBaseTypespec, enumTypespecHandle);
  ASSERT_NE(baseTypespecHandle, nullptr);
  EXPECT_EQ(vpi_get(vpiType, baseTypespecHandle), vpiIntTypespec);
  EXPECT_EQ(vpi_get_str(vpiName, baseTypespecHandle), nullptr);
  EXPECT_EQ(vpi_release_handle(baseTypespecHandle), 1);
  EXPECT_EQ(vpi_release_handle(enumTypespecHandle), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ResolvesCompactStaticSemanticEndpoints) {
  for (bool classIdentity : {false, true}) {
    SCOPED_TRACE(classIdentity);
    Fixture fixture;
    fixture.database = makeStaticSemanticEndpointDatabase(classIdentity);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;

    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

    char sourceName[] = "top.value";
    vpiHandle source = vpi_handle_by_name(sourceName, nullptr);
    ASSERT_NE(source, nullptr);
    EXPECT_EQ(vpi_get(vpiType, source),
              classIdentity ? vpiClassTypespec : vpiEnumTypespec);
    if (classIdentity) {
      EXPECT_EQ(vpi_get(vpiAutomatic, source), 1);
    }
    vpiHandle endpoint =
        vpi_handle(classIdentity ? vpiClassDefn : vpiTypedefAlias, source);
    ASSERT_NE(endpoint, nullptr);
    EXPECT_EQ(vpi_get(vpiType, endpoint),
              classIdentity ? vpiClassDefn : vpiEnumTypespec);
    if (classIdentity) {
      EXPECT_EQ(vpi_get(vpiAutomatic, endpoint), 1);
    }
    EXPECT_STREQ(vpi_get_str(vpiName, endpoint), "logic");
    EXPECT_EQ(vpi_compare_objects(source, endpoint), 0);
    EXPECT_EQ(vpi_release_handle(endpoint), 1);
    EXPECT_EQ(vpi_release_handle(source), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, ClassVariableTypespecDoesNotDependOnLiveValue) {
  // 37.33 detail 5: even a null class variable has its declared class type.
  // A built-in mailbox has a class typespec but no source class definition.
  for (unsigned variant = 0; variant != 3; ++variant) {
    SCOPED_TRACE(variant);
    bool builtin = variant == 1;
    Fixture fixture;
    fixture.database = builtin ? makeMailboxSemanticDatabase()
                       : variant == 2
                           ? makeAliasedClassSemanticDatabase()
                           : makeStaticSemanticEndpointDatabase(true);
    constexpr uint64_t objectOffset = 240;
    constexpr uint64_t physicalTypeOffset = 336;
    put32(fixture.database, objectOffset,
          designRecordKind(TALOS_RT_DESIGN_RECORD_STORAGE, vpiClassVar));
    put32(fixture.database, objectOffset + 4, TALOS_RT_DESIGN_CAP_READ);
    put64(fixture.database, objectOffset + 56, 64);
    put64(fixture.database, objectOffset + 64, 63);
    put64(fixture.database, objectOffset + 72, 0);
    put64(fixture.database, objectOffset + 80, 0);
    put32(fixture.database, physicalTypeOffset + 4,
          TALOS_RT_DESIGN_TYPE_SCALAR);
    put64(fixture.database, physicalTypeOffset + 8, 64);
    put64(fixture.database, physicalTypeOffset + 16, 63);
    put64(fixture.database, physicalTypeOffset + 24, 0);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;

    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle variable = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(variable, nullptr);
    EXPECT_EQ(vpi_get(vpiType, variable), vpiClassVar);
    EXPECT_EQ(vpi_get64(vpiObjId, variable), 0);
    vpiHandle typespec = vpi_handle(vpiClassTypespec, variable);
    ASSERT_NE(typespec, nullptr);
    EXPECT_EQ(vpi_get(vpiType, typespec), vpiClassTypespec);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    vpiHandle again = vpi_handle(vpiTypespec, variable);
    ASSERT_NE(again, nullptr);
    EXPECT_EQ(vpi_compare_objects(typespec, again), 1);
    EXPECT_EQ(vpi_handle(vpiTypedefAlias, typespec), nullptr);
    vpiHandle definition = vpi_handle(vpiClassDefn, typespec);
    if (builtin) {
      EXPECT_EQ(definition, nullptr);
    } else {
      ASSERT_NE(definition, nullptr);
      EXPECT_EQ(vpi_get(vpiType, definition), vpiClassDefn);
      EXPECT_STREQ(vpi_get_str(vpiName, definition), "logic");
      EXPECT_EQ(vpi_release_handle(definition), 1);
    }
    EXPECT_EQ(vpi_release_handle(again), 1);
    EXPECT_EQ(vpi_release_handle(typespec), 1);
    EXPECT_EQ(vpi_release_handle(variable), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignDatabase, RejectsOutOfBoundsCompactStaticSemanticEndpoints) {
  Fixture fixture;
  constexpr uint64_t semanticTypeOffset = 496 + kSemanticDirectorySize;
  for (bool classIdentity : {false, true}) {
    std::vector<uint8_t> malformed =
        makeStaticSemanticEndpointDatabase(classIdentity);
    const uint64_t semantic =
        semanticTypeOffset + uint64_t{classIdentity ? 10u : 8u} * 64;
    put32(malformed, semantic + (classIdentity ? 16 : 12),
          (uint32_t{3} << 30) | 1);
    put64(malformed, 32, imageChecksum(malformed));
    fixture.execution.design_database = malformed.data();
    fixture.execution.design_database_size = malformed.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  }
}

TEST(DesignDatabase, RejectsMalformedCompactStaticObjects) {
  Fixture fixture;
  constexpr uint64_t directoryOffset = 520;
  constexpr uint64_t semanticTypeOffset =
      directoryOffset + kSemanticDirectorySize;
  constexpr uint64_t semanticEdgeOffset = semanticTypeOffset + 2 * 64;
  constexpr uint64_t semanticRootOffset = semanticEdgeOffset + 24;
  constexpr uint64_t staticObjectOffset = semanticRootOffset + 2 * 8;
  constexpr uint64_t relationOffset = staticObjectOffset + 2 * 32;
  auto reject = [&](std::vector<uint8_t> malformed) {
    put64(malformed, 32, imageChecksum(malformed));
    fixture.execution.design_database = malformed.data();
    fixture.execution.design_database_size = malformed.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  };

  std::vector<uint8_t> malformed = makeCompactStaticObjectDatabase();
  put64(malformed, directoryOffset + 40, 1);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put32(malformed, semanticRootOffset + 8, uint32_t{3} << 30);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put32(malformed, semanticRootOffset, (uint32_t{3} << 30) | 1);
  put32(malformed, semanticRootOffset + 8, uint32_t{3} << 30);
  reject(std::move(malformed));

  for (uint32_t invalidSource :
       {uint32_t{0}, uint32_t{2} << 30, (uint32_t{1} << 30) | 1,
        (uint32_t{3} << 30) | 2, UINT32_MAX}) {
    malformed = makeCompactStaticObjectDatabase();
    put32(malformed, semanticRootOffset, invalidSource);
    reject(std::move(malformed));
  }

  malformed = makeCompactStaticObjectDatabase();
  put32(malformed, semanticRootOffset + 4, 2);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put16(malformed, staticObjectOffset + 28, vpiCallback);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  // Compact value-bearing records require the forthcoming immutable-value
  // side table and must not silently expose a broken vpi_get_value handle.
  put16(malformed, staticObjectOffset + 28, vpiParameter);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put16(malformed, staticObjectOffset + 30, 1);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put32(malformed, staticObjectOffset + 8, 1);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put32(malformed, staticObjectOffset + 12, 0);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put32(malformed, staticObjectOffset + 16, 28);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put64(malformed, staticObjectOffset + 32, 0);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put16(malformed, relationOffset + 14, designRelationSource(3, vpiSpecParam));
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  put32(malformed, relationOffset + 4, (uint32_t{3} << 30) | 2);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  // A named compact record must have exactly one matching name-index entry.
  put32(malformed, staticObjectOffset + 16, 0);
  reject(std::move(malformed));

  malformed = makeCompactStaticObjectDatabase();
  // Anonymous compact identities are only useful when a query can reach them.
  put64(malformed, 160, 0);
  put64(malformed, 168, 0);
  reject(std::move(malformed));
}

TEST(DesignDatabase,
     ResolvesPackedSemanticWidthsWithoutOptionalScalarPayloads) {
  using namespace talos::reflection;
  for (bool genericIntegral : {false, true}) {
    SCOPED_TRACE(genericIntegral);
    Fixture fixture;
    fixture.database = makeSemanticTraversalDatabase();
    HeaderView header(fixture.database.data());
    SemanticDirectoryView directory(fixture.database.data() +
                                    header.getReserved());
    if (genericIntegral) {
      // The associative key is independent of the packed aggregate fields.
      // Generic integral types carry an intrinsic range without HAS_RANGE.
      uint64_t offset =
          directory.getSemanticTypeOffset() + 3 * SemanticTypeLayout.size;
      put32(fixture.database, offset,
            TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL |
                (vpiBitTypespec
                 << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
      put64(fixture.database, offset + 32, 22);
      put64(fixture.database, offset + 40, 0);
      put64(fixture.database, field::HeaderChecksum,
            imageChecksum(fixture.database));
    }
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;
    ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    auto expectWidth = [&](uint64_t cursor, uint64_t expected) {
      uint64_t width = UINT64_MAX;
      EXPECT_EQ(
          talos_rt_cached_design_semantic_bit_width(context, {cursor}, &width),
          TALOS_RT_OK);
      EXPECT_EQ(width, expected);
    };
    expectWidth(6, 8); // Four packed elements, each a two-bit struct.
    expectWidth(7, 2); // Packed aggregate width comes from exact layout.
    expectWidth(8, 1); // Scalar logic has no explicit bit-width payload.
    expectWidth(9, 1); // Enum width comes from its base type.
    if (genericIntegral)
      expectWidth(4, 23);
    for (uint64_t cursor : {UINT64_C(1), UINT64_C(2), UINT64_C(11)}) {
      uint64_t width = UINT64_MAX;
      EXPECT_EQ(
          talos_rt_cached_design_semantic_bit_width(context, {cursor}, &width),
          TALOS_RT_EOF);
      EXPECT_EQ(width, 0u);
    }
    for (uint64_t cursor :
         {UINT64_C(0), directory.getSemanticTypeCount() + 1}) {
      uint64_t width = UINT64_MAX;
      EXPECT_EQ(
          talos_rt_cached_design_semantic_bit_width(context, {cursor}, &width),
          TALOS_RT_INVALID_HANDLE);
      EXPECT_EQ(width, 0u);
    }
    EXPECT_EQ(talos_rt_cached_design_semantic_bit_width(context, {9}, nullptr),
              TALOS_RT_INVALID_ARGUMENT);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(DesignDatabase, SupportsImmutableSourceOnlyVPIObjects) {
  Fixture fixture;
  fixture.database = makeSemanticTraversalDatabase();
  constexpr uint64_t objectOffset = 240;
  put32(
      fixture.database, objectOffset,
      designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiEnumTypespec));
  put32(fixture.database, objectOffset + 4, 0);
  // Static type metadata is independent of the 65-bit executable state image.
  put64(fixture.database, objectOffset + 56, 130);
  put64(fixture.database, objectOffset + 64, 129);
  constexpr uint64_t typeOffset = 336;
  put64(fixture.database, typeOffset + 8, 130);
  put64(fixture.database, typeOffset + 16, 129);
  constexpr uint64_t semanticRootOffset =
      496 + kSemanticDirectorySize + 11 * 64 + 10 * 24;
  put32(fixture.database, semanticRootOffset + 4, 8);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;

  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
  talos_rt_design_cursor_v1 object{};
  constexpr std::string_view name = "top.value";
  ASSERT_EQ(
      talos_rt_v1_design_lookup(&fixture.execution,
                                reinterpret_cast<const uint8_t *>(name.data()),
                                name.size(), &object),
      TALOS_RT_OK);
  talos_rt_design_info_v1 info{};
  ASSERT_EQ(talos_rt_v1_design_info(&fixture.execution, object, &info),
            TALOS_RT_OK);
  EXPECT_EQ(info.kind, TALOS_RT_DESIGN_RECORD_STATIC_OBJECT);
  EXPECT_EQ(info.handle.kind, TALOS_RT_DESCRIPTOR_INVALID);
  EXPECT_EQ(info.bit_width, 130u);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  uint32_t exactType = 0;
  ASSERT_EQ(talos_rt_cached_vpi_type(context, object, &exactType), TALOS_RT_OK);
  EXPECT_EQ(exactType, vpiEnumTypespec);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char mutableName[] = "top.value";
  vpiHandle handle = vpi_handle_by_name(mutableName, nullptr);
  ASSERT_NE(handle, nullptr);
  EXPECT_EQ(vpi_get(vpiType, handle), vpiEnumTypespec);
  EXPECT_EQ(vpi_get_str(vpiName, handle), nullptr);
  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);

  put32(fixture.database, objectOffset + 4, TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  handle = vpi_handle_by_name(mutableName, nullptr);
  ASSERT_NE(handle, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiName, handle), "value");
  EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);

  for (uint32_t forbiddenKind : {vpiClassObj, vpiCallback, vpiIterator}) {
    std::vector<uint8_t> malformed = fixture.database;
    put32(
        malformed, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, forbiddenKind));
    put64(malformed, 32, imageChecksum(malformed));
    fixture.execution.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  }
}

TEST(DesignDatabase, RejectsMalformedSemanticTraversalInventory) {
  Fixture fixture;
  fixture.database = makeSemanticTraversalDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);

  constexpr uint64_t directoryOffset = 496;
  constexpr uint64_t semanticTypeOffset =
      directoryOffset + kSemanticDirectorySize;
  constexpr uint64_t semanticEdgeOffset = semanticTypeOffset + 11 * 64;
  constexpr uint64_t semanticRootOffset = semanticEdgeOffset + 10 * 24;
  auto reject = [&](std::vector<uint8_t> malformed) {
    put64(malformed, 32, imageChecksum(malformed));
    fixture.execution.design_database = malformed.data();
    fixture.execution.design_database_size = malformed.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  };

  std::vector<uint8_t> malformed = fixture.database;
  put32(malformed, 12, static_cast<uint32_t>(malformed.size() - 4));
  reject(std::move(malformed));

  malformed = fixture.database;
  // The extension directory may not alias one of the sections it describes.
  put64(malformed, directoryOffset, directoryOffset);
  reject(std::move(malformed));

  malformed = fixture.database;
  put64(malformed, directoryOffset + 40, 2);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticRootOffset, 0);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset, TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset,
        TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY |
            TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE |
            (vpiBitTypespec << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticEdgeOffset, 99);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticEdgeOffset + 2 * 24, 2);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticEdgeOffset + 6 * 24 + 12, 0);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset + 12, 0);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset + 16, 0);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset + 2 * 64,
        TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY |
            TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset + 3 * 64,
        TALOS_RT_DESIGN_SEMANTIC_UNTYPED);
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset + 9 * 64,
        TALOS_RT_DESIGN_SEMANTIC_BIT | TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE |
            (vpiBitTypespec << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset + 6 * 64,
        TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT |
            TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE |
            TALOS_RT_DESIGN_SEMANTIC_TAGGED |
            (vpiStructTypespec
             << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  reject(std::move(malformed));

  malformed = fixture.database;
  put32(malformed, semanticTypeOffset + 5 * 64,
        TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY |
            TALOS_RT_DESIGN_SEMANTIC_SIGNED |
            TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE |
            TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE |
            (vpiPackedArrayTypespec
             << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT));
  reject(std::move(malformed));

  malformed = makeNamedSemanticTypespecDatabase();
  put32(malformed, 240,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiIntTypespec));
  reject(std::move(malformed));
}

TEST(VPI, StaticObjectsRequireExplicitTraversalRelations) {
  Fixture fixture;
  fixture.database = makeDatabase(false);
  constexpr uint64_t objectOffset = 240;
  constexpr uint64_t stringOffset = 416;
  constexpr uint64_t indexOffset = 448;
  put32(fixture.database, objectOffset,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiClassDefn));
  put32(fixture.database, objectOffset + 4, 0);
  put64(fixture.database, objectOffset + 80, 0);
  std::memcpy(fixture.database.data() + stringOffset + 4, "pkg::Name", 9);
  struct Entry {
    uint64_t hash;
    uint64_t name;
    uint64_t record;
  };
  std::array<Entry, 2> index{{
      {nameHash("top"), stringOffset, 176},
      {nameHash("pkg::Name"), stringOffset + 4, objectOffset},
  }};
  std::sort(index.begin(), index.end(),
            [](const Entry &left, const Entry &right) {
              return std::tie(left.hash, left.name) <
                     std::tie(right.hash, right.name);
            });
  for (size_t entry = 0; entry != index.size(); ++entry) {
    put64(fixture.database, indexOffset + entry * 24, index[entry].hash);
    put64(fixture.database, indexOffset + entry * 24 + 8, index[entry].name);
    put64(fixture.database, indexOffset + entry * 24 + 16, index[entry].record);
  }
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char moduleName[] = "top";
  char className[] = "pkg::Name";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  vpiHandle classDefinition = vpi_handle_by_name(className, nullptr);
  ASSERT_NE(module, nullptr);
  ASSERT_NE(classDefinition, nullptr);
  EXPECT_EQ(vpi_get(vpiType, classDefinition), vpiClassDefn);
  EXPECT_STREQ(vpi_get_str(vpiName, classDefinition), "Name");
  EXPECT_STREQ(vpi_get_str(vpiFullName, classDefinition), "pkg::Name");
  // The static record is physically linked below top for image reachability,
  // but no semantic relation exposes it from this module.
  EXPECT_EQ(vpi_iterate(vpiClassDefn, module), nullptr);

  EXPECT_EQ(vpi_release_handle(classDefinition), 1);
  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, TraversesExplicitStaticRelationsFromNullRoot) {
  Fixture fixture;
  fixture.database = makeRootStaticRelationDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  vpiHandle iterator = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(iterator, nullptr);
  vpiHandle package = vpi_scan(iterator);
  ASSERT_NE(package, nullptr);
  EXPECT_EQ(vpi_get(vpiType, package), vpiPackage);
  EXPECT_STREQ(vpi_get_str(vpiName, package), "pkg");
  EXPECT_STREQ(vpi_get_str(vpiFullName, package), "pkg::");
  EXPECT_EQ(vpi_scan(iterator), nullptr);

  char packageName[] = "pkg";
  vpiHandle byName = vpi_handle_by_name(packageName, nullptr);
  ASSERT_NE(byName, nullptr);
  EXPECT_EQ(vpi_get(vpiType, byName), vpiPackage);

  char className[] = "C";
  vpiHandle classDefinition = vpi_handle_by_name(className, package);
  ASSERT_NE(classDefinition, nullptr);
  EXPECT_EQ(vpi_get(vpiType, classDefinition), vpiClassDefn);
  EXPECT_STREQ(vpi_get_str(vpiFullName, classDefinition), "pkg::C");

  vpiHandle classes = vpi_iterate(vpiClassDefn, package);
  ASSERT_NE(classes, nullptr);
  vpiHandle traversedClass = vpi_scan(classes);
  ASSERT_NE(traversedClass, nullptr);
  EXPECT_EQ(vpi_compare_objects(traversedClass, classDefinition), 1);
  EXPECT_EQ(vpi_scan(classes), nullptr);
  vpiHandle classParent = vpi_handle(vpiScope, classDefinition);
  ASSERT_NE(classParent, nullptr);
  EXPECT_EQ(vpi_compare_objects(classParent, package), 1);

  char nestedName[] = "Nested";
  vpiHandle nestedClass = vpi_handle_by_name(nestedName, classDefinition);
  ASSERT_NE(nestedClass, nullptr);
  EXPECT_EQ(vpi_get(vpiType, nestedClass), vpiClassDefn);
  EXPECT_STREQ(vpi_get_str(vpiFullName, nestedClass), "pkg::C::Nested");

  vpiHandle nestedScopes = vpi_iterate(vpiInternalScope, classDefinition);
  ASSERT_NE(nestedScopes, nullptr);
  vpiHandle traversedNested = vpi_scan(nestedScopes);
  ASSERT_NE(traversedNested, nullptr);
  EXPECT_EQ(vpi_compare_objects(traversedNested, nestedClass), 1);
  vpiHandle method = vpi_scan(nestedScopes);
  ASSERT_NE(method, nullptr);
  EXPECT_EQ(vpi_get(vpiType, method), vpiFunction);
  EXPECT_STREQ(vpi_get_str(vpiName, method), "method");
  EXPECT_STREQ(vpi_get_str(vpiFullName, method), "pkg::C::method");
  EXPECT_EQ(vpi_scan(nestedScopes), nullptr);
  vpiHandle nestedParent = vpi_handle(vpiScope, nestedClass);
  ASSERT_NE(nestedParent, nullptr);
  EXPECT_EQ(vpi_compare_objects(nestedParent, classDefinition), 1);
  vpiHandle methodParent = vpi_handle(vpiScope, method);
  ASSERT_NE(methodParent, nullptr);
  EXPECT_EQ(vpi_compare_objects(methodParent, classDefinition), 1);

  EXPECT_EQ(vpi_release_handle(methodParent), 1);
  EXPECT_EQ(vpi_release_handle(method), 1);
  EXPECT_EQ(vpi_release_handle(nestedParent), 1);
  EXPECT_EQ(vpi_release_handle(traversedNested), 1);
  EXPECT_EQ(vpi_release_handle(nestedClass), 1);
  EXPECT_EQ(vpi_release_handle(classParent), 1);
  EXPECT_EQ(vpi_release_handle(traversedClass), 1);
  EXPECT_EQ(vpi_release_handle(classDefinition), 1);
  EXPECT_EQ(vpi_release_handle(byName), 1);
  EXPECT_EQ(vpi_release_handle(package), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, ReadsPackageDefinitionLocationAndInheritsLegacyTimescale) {
  Fixture fixture;
  fixture.database = makePackageDefinitionLocationDatabase();
  // This image has fixed definition coordinates and no package time rows.
  // Assign its physical root the stable ID of the execution's root scope.
  put64(fixture.database, get64(fixture.database, 40) + 8, 0);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  const talos_rt_dpi_scope_v1 root{0, UINT64_MAX, "$root", 5, -9, -12, 0};
  fixture.execution.dpi_scopes = &root;
  fixture.execution.dpi_scope_count = 1;
  fixture.execution.dpi_time_precision = -12;
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  vpiHandle iterator = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(iterator, nullptr);
  vpiHandle package = vpi_scan(iterator);
  ASSERT_NE(package, nullptr);
  EXPECT_EQ(vpi_get(vpiType, package), vpiPackage);
  EXPECT_STREQ(vpi_get_str(vpiDefFile, package), "$root");
  EXPECT_EQ(vpi_get(vpiDefLineNo, package), 7);
  EXPECT_EQ(vpi_get(vpiTimeUnit, package), -9);
  EXPECT_EQ(vpi_get(vpiTimePrecision, package), -12);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_scan(iterator), nullptr);

  EXPECT_EQ(vpi_release_handle(package), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, LexicalMethodDoesNotLeakThroughItsPhysicalModule) {
  Fixture fixture;
  fixture.database = makeClassMethodRelationDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);

  char moduleName[] = "top";
  char className[] = "pkg::C";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  vpiHandle classDefinition = vpi_handle_by_name(className, nullptr);
  ASSERT_NE(module, nullptr);
  ASSERT_NE(classDefinition, nullptr);

  // The executable record is physically reachable below top, but only its
  // generated lexical relations expose it through VPI.
  EXPECT_EQ(vpi_iterate(vpiTaskFunc, module), nullptr);

  vpiHandle internalScopes = vpi_iterate(vpiInternalScope, classDefinition);
  ASSERT_NE(internalScopes, nullptr);
  vpiHandle internalMethod = vpi_scan(internalScopes);
  ASSERT_NE(internalMethod, nullptr);
  EXPECT_EQ(vpi_get(vpiType, internalMethod), vpiFunction);
  EXPECT_EQ(vpi_scan(internalScopes), nullptr);

  vpiHandle methods = vpi_iterate(vpiMethods, classDefinition);
  ASSERT_NE(methods, nullptr);
  vpiHandle method = vpi_scan(methods);
  ASSERT_NE(method, nullptr);
  EXPECT_EQ(vpi_compare_objects(method, internalMethod), 1);
  EXPECT_EQ(vpi_scan(methods), nullptr);

  vpiHandle owner = vpi_handle(vpiScope, method);
  ASSERT_NE(owner, nullptr);
  EXPECT_EQ(vpi_compare_objects(owner, classDefinition), 1);

  EXPECT_EQ(vpi_release_handle(owner), 1);
  EXPECT_EQ(vpi_release_handle(method), 1);
  EXPECT_EQ(vpi_release_handle(internalMethod), 1);
  EXPECT_EQ(vpi_release_handle(classDefinition), 1);
  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(DesignDatabase, DoesNotTreatDerivedClassesAsLexicalContainment) {
  Fixture fixture;
  fixture.database = makeRootStaticRelationDatabase();
  constexpr uint64_t relations = 624;
  // Replace the nested-class containment pair with two legal semantic
  // vpiDerivedClasses edges. Neither direction implies lexical ownership.
  put32(fixture.database, relations + 48 + 4,
        (uint32_t{1} << 30) | uint32_t{3});
  put32(fixture.database, relations + 64 + 4,
        (uint32_t{1} << 30) | uint32_t{2});
  put32(fixture.database, relations + 64 + 8, 0);
  put16(fixture.database, relations + 64 + 12, vpiDerivedClasses);
  put16(fixture.database, relations + 80 + 12, vpiDerivedClasses);
  put16(fixture.database, relations + 80 + 14,
        designRelationSource(1, vpiClassDefn, true));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
}

TEST(DesignDatabase, RejectsMalformedIntrinsicVPIKinds) {
  auto expectRejected = [](std::vector<uint8_t> database) {
    put64(database, 32, imageChecksum(database));
    Fixture fixture;
    fixture.database = std::move(database);
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  };

  std::vector<uint8_t> missingStorageKind = makeDatabase();
  put32(missingStorageKind, 240, TALOS_RT_DESIGN_RECORD_STORAGE);
  expectRejected(std::move(missingStorageKind));

  std::vector<uint8_t> nonConcreteStorageKind = makeDatabase();
  put32(nonConcreteStorageKind, 240,
        designRecordKind(TALOS_RT_DESIGN_RECORD_STORAGE, vpiMemory));
  expectRejected(std::move(nonConcreteStorageKind));

  std::vector<uint8_t> reservedTypePayload = makeDatabase();
  put32(reservedTypePayload, 336,
        designRecordKind(TALOS_RT_DESIGN_RECORD_TYPE, vpiReg));
  expectRejected(std::move(reservedTypePayload));

  std::vector<uint8_t> missingNestedScopeKind = makeStatementDatabase();
  put32(missingNestedScopeKind, 240, TALOS_RT_DESIGN_RECORD_SCOPE);
  expectRejected(std::move(missingNestedScopeKind));

  std::vector<uint8_t> missingRelationSourceKind = makeStatementDatabase();
  put16(missingRelationSourceKind, 568 + 14, designRelationSource(1, 0));
  expectRejected(std::move(missingRelationSourceKind));

  std::vector<uint8_t> rootKindOnObject = makeRootStaticRelationDatabase();
  put16(rootKindOnObject, 624 + 16 + 14, designRelationSource(1, 0, true));
  expectRejected(std::move(rootKindOnObject));

  std::vector<uint8_t> mismatchedStaticParent =
      makeRootStaticRelationDatabase();
  put32(mismatchedStaticParent, 624 + 32 + 4,
        (uint32_t{1} << 30) | uint32_t{2});
  expectRejected(std::move(mismatchedStaticParent));

  std::vector<uint8_t> rootKindOnNestedScope =
      makeNestedModuleRelationDatabase();
  put16(rootKindOnNestedScope, 368 + 16 + 14, designRelationSource(0, 0, true));
  expectRejected(std::move(rootKindOnNestedScope));

  std::vector<uint8_t> unmarkedInternalProcess = makeCodeUnitDatabase();
  put32(unmarkedInternalProcess, 240,
        designRecordKind(TALOS_RT_DESIGN_RECORD_PROCESS, 0));
  expectRejected(std::move(unmarkedInternalProcess));
}

TEST(DesignDatabase, ValidatesCompactStatementAndSemanticSiteInventory) {
  Fixture fixture;
  fixture.database = makeStatementDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_VPI_READ;
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);
  constexpr size_t statements = 400;
  constexpr size_t sites = 520;
  constexpr size_t relations = 568;

  // The LRM permits both singular and iterative vpiForInitStmt traversal. A
  // merged MLIR declaration becomes two mode-tagged wire records at ordinal
  // zero.
  std::vector<uint8_t> dualMode = fixture.database;
  put16(dualMode, statements + 36, vpiFor);
  put16(dualMode, statements + 38, 0);
  put32(dualMode, statements + 24, 0);
  put16(dualMode, statements + 40 + 36, vpiNullStmt);
  put64(dualMode, 152, 2);
  put32(dualMode, sites + 8, 0);
  put16(dualMode, sites + 12, 1);
  put32(dualMode, sites + 16 + 8, 0);
  put16(dualMode, sites + 16 + 12, 2);
  put16(dualMode, relations + 16 + 12, vpiForInitStmt);
  put16(dualMode, relations + 16 + 14, designRelationSource(2, vpiFor));
  put16(dualMode, relations + 32 + 12, vpiForInitStmt);
  put16(dualMode, relations + 32 + 14, designRelationSource(2, vpiFor, true));
  put32(dualMode, relations + 32, 0);
  put32(dualMode, relations + 32 + 4, (uint32_t{2} << 30) | 1);
  put32(dualMode, relations + 32 + 8, 0);
  put64(dualMode, 136, 2);
  put64(dualMode, 32, imageChecksum(dualMode));
  fixture.execution.design_database = dualMode.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);

  // Scope-owned records use the exact module traversal selectors rather than
  // the behavioral vpiStmt relation. Cover a dense module continuous-assign
  // iterator followed by a distinct alias-statement iterator.
  std::vector<uint8_t> scopeRelations = fixture.database;
  for (size_t index = 0; index != 3; ++index) {
    size_t statement = statements + index * 40;
    put32(scopeRelations, statement + 8, UINT32_MAX);
    put32(scopeRelations, statement + 16, UINT32_MAX);
    put32(scopeRelations, statement + 24, 0);
    put16(scopeRelations, statement + 38, 0);
  }
  put16(scopeRelations, statements + 36, vpiContAssign);
  put16(scopeRelations, statements + 40 + 36, vpiContAssign);
  put16(scopeRelations, statements + 80 + 36, vpiAliasStmt);
  put64(scopeRelations, 152, 0);
  auto scopeRelation = [&](size_t index, uint32_t target, uint32_t ordinal,
                           uint16_t selector) {
    size_t relation = relations + index * 16;
    put32(scopeRelations, relation, 1);
    put32(scopeRelations, relation + 4, (uint32_t{2} << 30) | target);
    put32(scopeRelations, relation + 8, ordinal);
    put16(scopeRelations, relation + 12, selector);
    put16(scopeRelations, relation + 14,
          designRelationSource(0, vpiModule, true));
  };
  scopeRelation(0, 0, 0, vpiContAssign);
  scopeRelation(1, 1, 1, vpiContAssign);
  scopeRelation(2, 2, 0, vpiAliasStmt);
  put64(scopeRelations, 32, imageChecksum(scopeRelations));
  fixture.execution.design_database = scopeRelations.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);

  // Continuous assignments and alias statements are owned by their hierarchy
  // scope rather than by a process/function object.
  std::vector<uint8_t> scopeOwned = fixture.database;
  put32(scopeOwned, 400 + 40 + 8, UINT32_MAX);
  put32(scopeOwned, 400 + 40 + 16, UINT32_MAX);
  put32(scopeOwned, 400 + 80 + 16, 0);
  put64(scopeOwned, 152, 1);
  put64(scopeOwned, 168, 0);
  for (uint16_t kind : {vpiContAssign, vpiContAssignBit, vpiAliasStmt}) {
    put16(scopeOwned, 400 + 40 + 36, kind);
    put64(scopeOwned, 32, imageChecksum(scopeOwned));
    fixture.execution.design_database = scopeOwned.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK)
        << kind;
  }

  std::vector<uint8_t> scopeOwnedWithProcess = scopeOwned;
  put32(scopeOwnedWithProcess, 400 + 40 + 8, 0);
  put64(scopeOwnedWithProcess, 32, imageChecksum(scopeOwnedWithProcess));
  fixture.execution.design_database = scopeOwnedWithProcess.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);

  std::vector<uint8_t> crossScopeParent = fixture.database;
  put32(crossScopeParent, 400 + 8, UINT32_MAX);
  put32(crossScopeParent, 400 + 12, 0);
  put32(crossScopeParent, 400 + 24, 0);
  put16(crossScopeParent, 400 + 36, vpiContAssign);
  put32(crossScopeParent, 400 + 40 + 8, UINT32_MAX);
  put16(crossScopeParent, 400 + 40 + 36, vpiContAssignBit);
  put64(crossScopeParent, 152, 0);
  put64(crossScopeParent, 32, imageChecksum(crossScopeParent));
  fixture.execution.design_database = crossScopeParent.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);

  std::vector<uint8_t> behavioralWithoutProcess = fixture.database;
  put32(behavioralWithoutProcess, 400 + 40 + 8, UINT32_MAX);
  put64(behavioralWithoutProcess, 32, imageChecksum(behavioralWithoutProcess));
  fixture.execution.design_database = behavioralWithoutProcess.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);

  // Static traversal inventory includes statement kinds that are not eligible
  // for cbStmt, provided they have no semantic callback sites.
  std::vector<uint8_t> nonCallback = fixture.database;
  put16(nonCallback, 400 + 40 + 36, vpiNullStmt);
  put32(nonCallback, 400 + 80 + 16, 0);
  put32(nonCallback, relations + 32, 0);
  put32(nonCallback, relations + 32 + 8, 1);
  put16(nonCallback, relations + 32 + 14,
        designRelationSource(2, vpiNamedBegin, true));
  put64(nonCallback, 152, 1);
  put64(nonCallback, 32, imageChecksum(nonCallback));
  fixture.execution.design_database = nonCallback.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);

  std::vector<uint8_t> foreachWithoutScope = fixture.database;
  put16(foreachWithoutScope, statements + 40 + 36, vpiForeachStmt);
  put16(foreachWithoutScope, relations + 16 + 14,
        designRelationSource(2, vpiForeachStmt, true));
  put64(foreachWithoutScope, 32, imageChecksum(foreachWithoutScope));
  fixture.execution.design_database = foreachWithoutScope.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);

  auto rejected = [&](size_t offset, uint64_t value, unsigned width = 4) {
    std::vector<uint8_t> malformed = fixture.database;
    if (width == 8)
      put64(malformed, offset, value);
    else if (width == 2)
      put16(malformed, offset, static_cast<uint16_t>(value));
    else
      put32(malformed, offset, static_cast<uint32_t>(value));
    put64(malformed, 32, imageChecksum(malformed));
    fixture.execution.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  };
  rejected(statements, 0, 8);                     // zero statement ID
  rejected(statements + 40, 50, 8);               // unsorted statement IDs
  rejected(statements + 40, 100, 8);              // duplicate ID
  rejected(statements + 40 + 36, vpiNullStmt, 2); // site on non-cbStmt
  rejected(statements + 16, 1);                   // parent cycle
  rejected(statements + 40 + 8, 1);               // missing owner
  rejected(statements + 12, 0);                   // scope differs from owner
  rejected(statements + 16, 2);                   // out-of-range parent
  rejected(statements + 20, 0);                   // source without line
  rejected(statements + 20, 42);                  // source string out of range
  rejected(statements + 24, 0);                   // named block without name
  rejected(statements + 40 + 24, 37);             // name on non-named statement
  rejected(statements + 38, 4, 2);                // reserved statement flags
  rejected(sites, 0, 8);                          // zero site ID
  rejected(sites + 16, 1000, 8);                  // duplicate site ID
  rejected(sites + 16, 900, 8);                   // unsorted site IDs
  rejected(sites + 8, 3);                         // missing statement target
  rejected(sites + 12, 2, 2);                     // illegal named-block phase
  rejected(sites + 16 + 12, 2, 2);                // duplicate for phase
  rejected(sites + 32 + 12, 0, 2);                // missing for increment
  rejected(sites + 14, 1, 2);                     // reserved flags
  rejected(128, 176, 8);                          // statement/scope overlap
  rejected(144, statements, 8);                   // site/statement overlap
  rejected(128, fixture.database.size() + 1, 8);  // statement past image
  rejected(144, fixture.database.size() + 1, 8);  // site past image
  rejected(136, UINT64_MAX, 8);                   // statement span overflow
  rejected(152, UINT64_MAX, 8);                   // site span overflow
  rejected(136, uint64_t{UINT32_MAX} + 1, 8);     // statement index cap
  rejected(152, uint64_t{UINT32_MAX} + 1, 8);     // site index cap
  rejected(relations, 1);                         // missing source object
  rejected(relations + 4, (uint32_t{2} << 30) | 3); // missing statement
  rejected(relations + 4, (uint32_t{1} << 30) | 1); // missing object
  rejected(relations + 4, uint32_t{3} << 30);       // reserved target table
  rejected(relations + 4, 1);     // scope kind is outside vpiStmt target set
  rejected(relations + 8, 1);     // non-dense handle ordinal
  rejected(relations + 12, 0, 2); // illegal selector
  rejected(relations + 14, designRelationSource(1, vpiInitial, true),
           2); // selector is not legal in iterate mode
  rejected(relations + 14, uint16_t{3u << 14} | vpiInitial, 2);
  rejected(relations + 16 + 14, designRelationSource(2, vpiFor, true), 2);
  rejected(relations + 16 + 4, uint32_t{2} << 30); // duplicate incoming edge
  rejected(relations + 32 + 8, 2);                 // iterate ordinal gap
  rejected(relations + 32 + 14, designRelationSource(2, vpiNamedFork),
           2);                                    // source kind inconsistency
  rejected(statements + 80 + 16, UINT32_MAX);     // target ownership mismatch
  rejected(statements + 80 + 36, vpiCaseItem, 2); // illegal traversal target
  {
    std::vector<uint8_t> malformed = fixture.database;
    std::swap_ranges(malformed.begin() + relations + 16,
                     malformed.begin() + relations + 32,
                     malformed.begin() + relations + 32);
    put64(malformed, 32, imageChecksum(malformed));
    fixture.execution.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              TALOS_RT_INVALID_DESIGN);
  }
  rejected(160, 176, 8);                         // relation/header overlap
  rejected(160, statements, 8);                  // relation/statement overlap
  rejected(160, fixture.database.size() + 1, 8); // relation past image
  rejected(168, UINT64_MAX, 8);                  // relation span overflow
  rejected(168, uint64_t{UINT32_MAX} + 1, 8);    // relation index cap

  fixture.execution.design_database = fixture.database.data();
  fixture.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                            TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                            TALOS_RT_EXECUTION_WAVEFORM_METADATA;
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(DesignDatabase, TraversesRecursiveAggregateTypesAndRejectsCycles) {
  Fixture fixture;
  fixture.database = makeAggregateDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  ASSERT_EQ(talos_rt_v1_design_validate(&fixture.execution), TALOS_RT_OK);

  talos_rt_design_cursor_v1 object{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &fixture.execution,
                reinterpret_cast<const uint8_t *>("top.value"), 9, &object),
            TALOS_RT_OK);
  talos_rt_design_info_v1 objectInfo{};
  ASSERT_EQ(talos_rt_v1_design_info(&fixture.execution, object, &objectInfo),
            TALOS_RT_OK);

  talos_rt_design_type_info_v1 structInfo{};
  ASSERT_EQ(talos_rt_v1_design_type_info(&fixture.execution,
                                         {objectInfo.type_offset}, &structInfo),
            TALOS_RT_OK);
  EXPECT_EQ(structInfo.kind, TALOS_RT_DESIGN_TYPE_STRUCT);
  EXPECT_EQ(structInfo.flags,
            TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED);
  EXPECT_EQ(structInfo.child_count, 1u);

  talos_rt_design_cursor_v1 field{};
  ASSERT_EQ(talos_rt_v1_design_type_child(&fixture.execution,
                                          {objectInfo.type_offset}, 0, &field),
            TALOS_RT_OK);
  talos_rt_design_type_info_v1 fieldInfo{};
  ASSERT_EQ(talos_rt_v1_design_type_info(&fixture.execution, field, &fieldInfo),
            TALOS_RT_OK);
  EXPECT_EQ(fieldInfo.kind, TALOS_RT_DESIGN_TYPE_FIELD);
  EXPECT_EQ(fieldInfo.ordinal, 0u);
  EXPECT_EQ(fieldInfo.packed_offset, 0u);

  const uint8_t *name = nullptr;
  uint64_t nameSize = 0;
  ASSERT_EQ(
      talos_rt_v1_design_name(&fixture.execution, field, &name, &nameSize),
      TALOS_RT_OK);
  EXPECT_EQ(std::string_view(reinterpret_cast<const char *>(name), nameSize),
            "value");
  talos_rt_design_type_info_v1 scalarInfo{};
  ASSERT_EQ(talos_rt_v1_design_type_info(&fixture.execution,
                                         fieldInfo.element_type, &scalarInfo),
            TALOS_RT_OK);
  EXPECT_EQ(scalarInfo.kind, TALOS_RT_DESIGN_TYPE_SCALAR);
  EXPECT_EQ(scalarInfo.bit_width, 65u);
  EXPECT_EQ(scalarInfo.range_left, 64);

  constexpr uint64_t fieldTypeOffset = 336 + 80;
  constexpr uint64_t rootTypeOffset = 336;
  put64(fixture.database, fieldTypeOffset + 32, rootTypeOffset);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(DesignDatabase, UnpackedStructPaddingStillChecksFieldBounds) {
  Fixture fixture;
  fixture.database = makeAggregateDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.state_bit_count = 128;
  constexpr uint64_t object = 240, structure = 336, field = 416;
  put32(fixture.database, structure + 4,
        TALOS_RT_DESIGN_TYPE_STRUCT | (TALOS_RT_DESIGN_TYPE_FOUR_STATE << 8));
  put64(fixture.database, object + 56, 128);
  put64(fixture.database, structure + 8, 128);
  put64(fixture.database, structure + 16, 127);
  // A 65-bit field in 128-bit unpacked storage may have leading/tail padding.
  for (uint64_t offset : {0u, 32u, 63u, 64u}) {
    put64(fixture.database, field + 64, offset);
    put64(fixture.database, 32, imageChecksum(fixture.database));
    EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
              offset <= 63 ? TALOS_RT_OK : TALOS_RT_INVALID_DESIGN);
  }
  // The same gap is still forbidden for packed structs.
  put32(fixture.database, structure + 4,
        TALOS_RT_DESIGN_TYPE_STRUCT |
            ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED)
             << 8));
  put64(fixture.database, field + 64, 0);
  put64(fixture.database, 32, imageChecksum(fixture.database));
  EXPECT_EQ(talos_rt_v1_design_validate(&fixture.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(DesignDatabase, RejectsCorruptionAndUnauthorizedWrites) {
  Fixture sourceMetadata;
  constexpr uint64_t scopeOffset = 176;
  constexpr uint64_t stringOffset = 416;
  put64(sourceMetadata.database, scopeOffset + 48, stringOffset);
  put64(sourceMetadata.database, scopeOffset + 56, (UINT64_C(12) << 32) | 7);
  put64(sourceMetadata.database, 32, imageChecksum(sourceMetadata.database));
  EXPECT_EQ(talos_rt_v1_design_validate(&sourceMetadata.execution),
            TALOS_RT_OK);
  put64(sourceMetadata.database, scopeOffset + 56, UINT64_C(12) << 32);
  put64(sourceMetadata.database, 32, imageChecksum(sourceMetadata.database));
  EXPECT_EQ(talos_rt_v1_design_validate(&sourceMetadata.execution),
            TALOS_RT_INVALID_DESIGN);

  Fixture inconsistentScalarRange;
  constexpr uint64_t typeOffset = 336;
  put64(inconsistentScalarRange.database, typeOffset + 16, 63);
  put64(inconsistentScalarRange.database, 32,
        imageChecksum(inconsistentScalarRange.database));
  EXPECT_EQ(talos_rt_v1_design_validate(&inconsistentScalarRange.execution),
            TALOS_RT_INVALID_DESIGN);

  Fixture corrupt;
  corrupt.database[240 + 16] ^= 1;
  EXPECT_EQ(talos_rt_v1_design_validate(&corrupt.execution),
            TALOS_RT_INVALID_DESIGN);
  talos_rt_context *context = nullptr;
  EXPECT_EQ(talos_rt_v1_context_create_for_design(&corrupt.execution, &context),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(context, nullptr);

  Fixture outOfBounds;
  outOfBounds.execution.state_bit_count = 64;
  EXPECT_EQ(talos_rt_v1_design_validate(&outOfBounds.execution),
            TALOS_RT_INVALID_DESIGN);

  Fixture twoState;
  put32(twoState.database, typeOffset + 4,
        TALOS_RT_DESIGN_TYPE_SCALAR | (TALOS_RT_DESIGN_TYPE_PACKED << 8));
  put64(twoState.database, 32, imageChecksum(twoState.database));
  ASSERT_EQ(
      talos_rt_v1_context_create_for_design(&twoState.execution, &context),
      TALOS_RT_OK);
  talos_rt_design_cursor_v1 twoStateObject{};
  ASSERT_EQ(
      talos_rt_v1_design_lookup(&twoState.execution,
                                reinterpret_cast<const uint8_t *>("top.value"),
                                9, &twoStateObject),
      TALOS_RT_OK);
  std::array<uint64_t, 2> twoStateValue{{UINT64_MAX, 1}};
  std::array<uint64_t, 2> ignoredUnknown{{UINT64_MAX, 1}};
  ASSERT_EQ(talos_rt_v1_design_write(context, twoStateObject,
                                     twoStateValue.data(),
                                     ignoredUnknown.data(), 65),
            TALOS_RT_OK);
  std::array<uint64_t, 2> readValue{}, readUnknown{{UINT64_MAX, UINT64_MAX}};
  ASSERT_EQ(talos_rt_v1_design_read(context, twoStateObject, readValue.data(),
                                    readUnknown.data(), 65),
            TALOS_RT_OK);
  EXPECT_EQ(readValue, twoStateValue);
  EXPECT_EQ(readUnknown, (std::array<uint64_t, 2>{0, 0}));
  talos_rt_v1_context_destroy(context);
  context = nullptr;

  Fixture readOnly;
  readOnly.database = makeDatabase(false);
  readOnly.execution.design_database = readOnly.database.data();
  readOnly.execution.design_database_size = readOnly.database.size();
  readOnly.execution.flags = TALOS_RT_EXECUTION_HAS_BYTECODE |
                             TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE |
                             TALOS_RT_EXECUTION_VPI_READ;
  ASSERT_EQ(
      talos_rt_v1_context_create_for_design(&readOnly.execution, &context),
      TALOS_RT_OK);
  talos_rt_design_cursor_v1 object{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &readOnly.execution,
                reinterpret_cast<const uint8_t *>("top.value"), 9, &object),
            TALOS_RT_OK);
  std::array<uint64_t, 2> value{};
  EXPECT_EQ(
      talos_rt_v1_design_write(context, object, value.data(), nullptr, 65),
      TALOS_RT_PERMISSION_DENIED);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, DoesNotInferImportsFromPhysicalChildren) {
  Fixture fixture;
  fixture.database = makeCodeUnitDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  char moduleName[] = "top";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  ASSERT_NE(module, nullptr);
  // A local function has a kind permitted by vpiImport, but it is not an
  // imported declaration. IEEE 1800-2023 37.12 keeps these relations distinct.
  EXPECT_EQ(vpi_iterate(vpiImport, module), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  vpiHandle methods = vpi_iterate(vpiTaskFunc, module);
  ASSERT_NE(methods, nullptr);
  vpiHandle method = vpi_scan(methods);
  ASSERT_NE(method, nullptr);
  EXPECT_EQ(vpi_get(vpiType, method), vpiFunction);
  EXPECT_STREQ(vpi_get_str(vpiFullName, method), "top.fn");
  EXPECT_EQ(vpi_scan(methods), nullptr);
  vpiHandle owner = vpi_handle(vpiScope, method);
  ASSERT_NE(owner, nullptr);
  EXPECT_EQ(vpi_compare_objects(owner, module), 1);
  EXPECT_EQ(vpi_release_handle(owner), 1);
  EXPECT_EQ(vpi_release_handle(method), 1);
  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, RootDiscoveryDoesNotInventModuleScopeRelations) {
  Fixture fixture;
  fixture.database = makeStatementDatabase();
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

  vpiHandle modules = vpi_iterate(vpiModule, nullptr);
  ASSERT_NE(modules, nullptr);
  vpiHandle module = vpi_scan(modules);
  ASSERT_NE(module, nullptr);
  EXPECT_EQ(vpi_get(vpiType, module), vpiModule);
  EXPECT_STREQ(vpi_get_str(vpiFullName, module), "top.child");
  EXPECT_EQ(vpi_scan(modules), nullptr);
  // 37.5 has no vpiScope query on modules. The dotted spelling does not add it.
  EXPECT_EQ(vpi_handle(vpiScope, module), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, LexicalObjectsRequireExplicitParentRelations) {
  for (bool codeUnit : {false, true}) {
    SCOPED_TRACE(codeUnit ? "anchored code unit" : "static class definition");
    Fixture fixture;
    fixture.database = codeUnit ? makeCodeUnitDatabase() : makeDatabase(false);
    if (codeUnit) {
      put32(fixture.database, 336 + 4, TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR);
    } else {
      put32(
          fixture.database, 240,
          designRecordKind(TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, vpiClassDefn));
      put32(fixture.database, 240 + 4, 0);
    }
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    fixture.execution.flags &= ~TALOS_RT_EXECUTION_VPI_WRITE;
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);

    char methodName[] = "top.fn";
    char className[] = "top.value";
    vpiHandle object =
        vpi_handle_by_name(codeUnit ? methodName : className, nullptr);
    ASSERT_NE(object, nullptr);
    EXPECT_EQ(vpi_handle(vpiScope, object), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_release_handle(object), 1);
    talos_rt_v1_context_destroy(context);
  }
}

TEST(VPI, PhysicalArraysRetainTheirDeclaredContainmentQueries) {
  Fixture fixture;
  fixture.database = makeVPITypedArrayDatabase(
      vpiLogicTypespec, TALOS_RT_DESIGN_SEMANTIC_LOGIC, 1,
      TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE);
  put32(fixture.database, 176,
        designRecordKind(TALOS_RT_DESIGN_RECORD_SCOPE, vpiModule));
  put64(fixture.database, 32, imageChecksum(fixture.database));
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  char moduleName[] = "top";
  char arrayName[] = "top.value";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  vpiHandle array = vpi_handle_by_name(arrayName, nullptr);
  ASSERT_NE(module, nullptr);
  ASSERT_NE(array, nullptr);
  for (int selector : {vpiVariables, vpiRegArray, vpiMemory}) {
    SCOPED_TRACE(selector);
    vpiHandle iterator = vpi_iterate(selector, module);
    ASSERT_NE(iterator, nullptr);
    vpiHandle child = vpi_scan(iterator);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(vpi_compare_objects(child, array), 1);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_release_handle(child), 1);
  }
  EXPECT_EQ(vpi_release_handle(array), 1);
  EXPECT_EQ(vpi_release_handle(module), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(VPI, VirtualInterfaceIterationDoesNotRequireOptionalVariableIndex) {
  Fixture fixture;
  fixture.database = makeManagedScalarDatabase(vpiVirtualInterfaceVar, false,
                                               false, vpiModule);
  fixture.execution.design_database = fixture.database.data();
  fixture.execution.design_database_size = fixture.database.size();
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&fixture.execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  char moduleName[] = "top";
  char variableName[] = "top.value";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  vpiHandle variable = vpi_handle_by_name(variableName, nullptr);
  ASSERT_NE(module, nullptr);
  ASSERT_NE(variable, nullptr);
  vpiHandle iterator = vpi_iterate(vpiVirtualInterfaceVar, module);
  ASSERT_NE(iterator, nullptr);
  vpiHandle use = vpi_handle(vpiUse, iterator);
  ASSERT_NE(use, nullptr);
  EXPECT_EQ(vpi_compare_objects(use, module), 1);
  vpiHandle child = vpi_scan(iterator);
  ASSERT_NE(child, nullptr);
  EXPECT_EQ(vpi_get(vpiType, child), vpiVirtualInterfaceVar);
  EXPECT_EQ(vpi_compare_objects(child, variable), 1);
  vpiHandle scope = vpi_handle(vpiScope, child);
  ASSERT_NE(scope, nullptr);
  EXPECT_EQ(vpi_compare_objects(scope, module), 1);
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (vpiHandle handle : {scope, child, use, variable, module})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  talos_rt_v1_context_destroy(context);
}

// Append within the anonymous namespace in DesignBytecodeTest.cpp. This uses
// its existing valid builtin semantic image and frame-checksum helpers.
struct VPIThreadQueryProbe {
  talos_rt_object_v1 *object = nullptr;
  uint32_t waitKind = 0;
  std::array<const talos_rt_process_descriptor_v1 *, 2> childDescriptors{};
  std::array<uint64_t, 3> processTokens{};
  std::vector<vpiHandle> threads;
  unsigned activeQueries = 0;
};

VPIThreadQueryProbe *activeThreadQueryProbe = nullptr;

talos_rt_status threadQueryRequirements(uint64_t *size, uint64_t *alignment) {
  if (!size || !alignment)
    return TALOS_RT_INVALID_ARGUMENT;
  *size = 0;
  *alignment = 1;
  return TALOS_RT_OK;
}

talos_rt_status threadQueryExecute(talos_rt_process_instance_v1 *instance) {
  if (!instance || !instance->context || !instance->action ||
      !activeThreadQueryProbe)
    return TALOS_RT_INVALID_ARGUMENT;
  auto &probe = *activeThreadQueryProbe;
  instance->native_handle = instance;
  const uint64_t self = talos_rt_v1_process_current(instance->context);
  const uint64_t id = instance->descriptor->handle.id;
  if (instance->continuation == 0) {
    probe.processTokens[id - 1] = self;
    if (id == 1) {
      for (const auto *descriptor : probe.childDescriptors) {
        talos_rt_process_instance_v1 *child = nullptr;
        auto status = talos_rt_v1_process_instance_create_for_context(
            instance->context, descriptor, &child);
        if (status != TALOS_RT_OK)
          return status;
        status = talos_rt_v1_scheduler_add(instance->context, child, 0);
        if (status != TALOS_RT_OK) {
          talos_rt_v1_process_instance_destroy(child);
          return status;
        }
      }
    }
    auto *wait = static_cast<talos_rt_wait_record_v1 *>(instance->frame);
    auto *entry = reinterpret_cast<talos_rt_wait_entry_v1 *>(wait + 1);
    *wait = {TALOS_RT_VERSION,
             probe.waitKind,
             probe.waitKind == TALOS_RT_SUSPEND_MAILBOX
                 ? uint32_t{TALOS_RT_WAIT_MAILBOX_NOT_EMPTY}
                 : 0u,
             1,
             probe.waitKind == TALOS_RT_SUSPEND_SEMAPHORE ? UINT64_C(1) : 0,
             0};
    *entry = {talos_rt_managed_word_from_object(probe.object),
              TALOS_RT_WAIT_EDGE_NONE, 0};
    *instance->action = {TALOS_RT_FRAGMENT_SUSPEND,
                         probe.waitKind,
                         1,
                         TALOS_RT_ACTION_FRAME_WAIT_RECORD,
                         0,
                         sizeof(*wait) + sizeof(*entry)};
    return TALOS_RT_OK;
  }

  // The scheduler invokes this native execution callback while its actual
  // process token is active. Exercise reentrant VPI without fabricating state.
  unsigned active = 0;
  for (vpiHandle thread : probe.threads) {
    if (vpi_get(vpiType, thread) != vpiThread)
      continue;
    if (vpi_get(vpiActive, thread)) {
      ++active;
      EXPECT_EQ(vpi_get(vpiAllocScheme, thread), vpiAutomaticScheme);
      EXPECT_EQ(talos_rt_v1_process_current(instance->context), self);
    }
  }
  EXPECT_EQ(active, 1u);
  ++probe.activeQueries;
  *instance->action = {
      TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
  return TALOS_RT_OK;
}

void threadQueryDestroy(talos_rt_process_instance_v1 *instance) {
  instance->native_handle = nullptr;
}

struct VPIThreadNativeFixture {
  const talos_rt_frame_field_v1 field{TALOS_RT_FRAME_WAIT,
                                      TALOS_RT_FRAME_FIELD_FLAGS_NONE,
                                      0,
                                      sizeof(talos_rt_wait_record_v1) +
                                          sizeof(talos_rt_wait_entry_v1),
                                      8,
                                      0};
  std::array<uint32_t, 2> continuations{0, 1};
  talos_rt_frame_layout_v1 layout{};
  talos_rt_process_descriptor_v1 descriptor{};

  explicit VPIThreadNativeFixture(uint64_t id) {
    layout = {TALOS_RT_VERSION,
              0,
              field.size,
              8,
              &field,
              1,
              static_cast<uint32_t>(continuations.size()),
              continuations.data(),
              0};
    layout.checksum = frameChecksum(layout);
    descriptor = {{TALOS_RT_DESCRIPTOR_PROCESS, 0, id},
                  TALOS_RT_VERSION,
                  0,
                  TALOS_RT_TIER_MASK_NATIVE,
                  0,
                  &layout,
                  threadQueryRequirements,
                  threadQueryExecute,
                  threadQueryDestroy,
                  nullptr,
                  nullptr,
                  nullptr};
  }
};

TEST(VPI, WaitingThreadsUseRealSchedulerIdentityAndExpireWithExecution) {
  for (uint32_t semanticKind :
       {TALOS_RT_DESIGN_SEMANTIC_MAILBOX, TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE}) {
    for (bool derived : {false, true}) {
      SCOPED_TRACE(semanticKind);
      SCOPED_TRACE(derived);
      Fixture fixture;
      fixture.database = makeBuiltinClassVariableDatabase(semanticKind);
      fixture.execution.design_database = fixture.database.data();
      fixture.execution.design_database_size = fixture.database.size();
      talos_rt_context *context = nullptr;
      ASSERT_EQ(
          talos_rt_v1_context_create_for_design(&fixture.execution, &context),
          TALOS_RT_OK);
      talos_rt_gc_lane_v1 *lane = nullptr;
      ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
      VPIThreadQueryProbe probe;
      activeThreadQueryProbe = &probe;
      const bool mailbox = semanticKind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX;
      probe.waitKind =
          mailbox ? TALOS_RT_SUSPEND_MAILBOX : TALOS_RT_SUSPEND_SEMAPHORE;
      if (mailbox) {
        ASSERT_EQ(talos_rt_v1_mailbox_create_typed(
                      lane, 41, TALOS_RT_ELEMENT_BITS, 0, 4, 4, 32, nullptr, 0,
                      0, &probe.object),
                  TALOS_RT_OK);
      } else {
        ASSERT_EQ(talos_rt_v1_semaphore_create(lane, 0, &probe.object),
                  TALOS_RT_OK);
      }
      talos_rt_gc_root_v1 objectRoot{};
      ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &objectRoot, &probe.object),
                TALOS_RT_OK);
      const uint64_t payloadOffset = sizeof(talos_rt_managed_word_v1);
      talos_rt_trace_entry_v1 payloadTrace{};
      payloadTrace.offset = payloadOffset;
      payloadTrace.count = 1;
      payloadTrace.kind = TALOS_RT_TRACE_STRONG;
      payloadTrace.slot_kind = mailbox ? TALOS_RT_MANAGED_SLOT_MAILBOX
                                       : TALOS_RT_MANAGED_SLOT_SEMAPHORE;
      talos_rt_trace_layout_v1 baseLayout{TALOS_RT_VERSION,
                                          0,
                                          payloadOffset +
                                              sizeof(talos_rt_managed_word_v1),
                                          alignof(talos_rt_managed_word_v1),
                                          &payloadTrace,
                                          1};
      talos_rt_trace_entry_v1 embedded{};
      embedded.kind = TALOS_RT_TRACE_EMBEDDED;
      embedded.count = 1;
      embedded.child_layout = &baseLayout;
      talos_rt_trace_layout_v1 derivedLayout{
          TALOS_RT_VERSION,     0,         baseLayout.size,
          baseLayout.alignment, &embedded, 1};
      talos_rt_class_descriptor_v1 base{}, descendant{};
      base.version = descendant.version = TALOS_RT_VERSION;
      base.class_id = 1;
      descendant.class_id = 2;
      base.instance_size = descendant.instance_size = baseLayout.size;
      base.instance_alignment = descendant.instance_alignment =
          baseLayout.alignment;
      base.layout = &baseLayout;
      descendant.layout = &derivedLayout;
      descendant.base = &base;
      base.builtin_base_kind = mailbox ? TALOS_RT_BUILTIN_CLASS_MAILBOX
                                       : TALOS_RT_BUILTIN_CLASS_SEMAPHORE;
      base.builtin_base_offset = payloadOffset;
      const uint64_t payloadIdentity = talos_rt_v1_object_id(probe.object);
      if (derived) {
        ASSERT_EQ(talos_rt_v1_class_register(context, &base), TALOS_RT_OK);
        ASSERT_EQ(talos_rt_v1_class_register(context, &descendant),
                  TALOS_RT_OK);
        talos_rt_object_v1 *outer = nullptr;
        ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descendant, &outer),
                  TALOS_RT_OK);
        const uint64_t payload =
            talos_rt_managed_word_from_object(probe.object);
        ASSERT_EQ(talos_rt_v1_object_write(outer, payloadOffset, &payload,
                                           sizeof(payload)),
                  TALOS_RT_OK);
        probe.object = outer;
      }
      talos_rt_design_cursor_v1 storage{};
      char name[] = "top.value";
      ASSERT_EQ(talos_rt_v1_design_lookup(
                    &fixture.execution, reinterpret_cast<const uint8_t *>(name),
                    std::strlen(name), &storage),
                TALOS_RT_OK);
      const uint64_t word = talos_rt_managed_word_from_object(probe.object);
      ASSERT_EQ(talos_rt_v1_design_write(context, storage, &word, nullptr, 64),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
      vpiHandle variable = vpi_handle_by_name(name, nullptr);
      ASSERT_NE(variable, nullptr);
      vpiHandle object = vpi_handle(vpiClassObj, variable);
      ASSERT_NE(object, nullptr);
      EXPECT_EQ(vpi_get64(vpiObjId, object),
                static_cast<PLI_INT64>(talos_rt_v1_object_id(probe.object)));
      if (derived) {
        EXPECT_NE(vpi_get64(vpiObjId, object),
                  static_cast<PLI_INT64>(payloadIdentity));
      }
      EXPECT_EQ(vpi_iterate(vpiWaitingProcesses, object), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);

      VPIThreadNativeFixture parentFixture(1), firstFixture(2),
          secondFixture(3);
      probe.childDescriptors = {&firstFixture.descriptor,
                                &secondFixture.descriptor};
      talos_rt_process_instance_v1 *parentInstance = nullptr;
      ASSERT_EQ(talos_rt_v1_process_instance_create_for_context(
                    context, &parentFixture.descriptor, &parentInstance),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_scheduler_add(context, parentInstance, 0),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
      for (uint64_t token : probe.processTokens) {
        ASSERT_NE(token, 0u);
        talos_rt_process_state status{};
        ASSERT_EQ(talos_rt_v1_process_status(context, token, &status),
                  TALOS_RT_OK);
        EXPECT_EQ(status, TALOS_RT_PROCESS_WAITING);
      }
      vpiHandle waiting = vpi_iterate(vpiWaitingProcesses, object);
      ASSERT_NE(waiting, nullptr);
      EXPECT_EQ(vpi_get(vpiIteratorType, waiting), vpiWaitingProcesses);
      vpiHandle use = vpi_handle(vpiUse, waiting);
      ASSERT_NE(use, nullptr);
      EXPECT_EQ(vpi_compare_objects(use, object), 1);
      EXPECT_EQ(vpi_release_handle(use), 1);
      while (vpiHandle thread = vpi_scan(waiting)) {
        probe.threads.push_back(thread);
        EXPECT_EQ(vpi_get(vpiType, thread), vpiThread);
        EXPECT_EQ(vpi_get(vpiAllocScheme, thread), vpiAutomaticScheme);
        EXPECT_EQ(vpi_get(vpiActive, thread), 0);
        EXPECT_EQ(vpi_get(vpiIsProtected, thread), 0);
      }
      ASSERT_EQ(probe.threads.size(), 3u);
      vpiHandle parent = nullptr;
      std::vector<vpiHandle> parentAliases;
      for (vpiHandle thread : probe.threads) {
        vpiHandle owner = vpi_handle(vpiParent, thread);
        if (owner)
          parentAliases.push_back(owner);
        else {
          EXPECT_EQ(vpi_chk_error(nullptr), 0);
          EXPECT_EQ(parent, nullptr);
          parent = thread;
        }
      }
      ASSERT_NE(parent, nullptr);
      ASSERT_EQ(parentAliases.size(), 2u);
      for (vpiHandle alias : parentAliases) {
        EXPECT_EQ(vpi_compare_objects(parent, alias), 1);
        EXPECT_EQ(vpi_release_handle(alias), 1);
      }
      EXPECT_EQ(vpi_handle(vpiOrigin, parent), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
      EXPECT_EQ(vpi_handle(vpiFrame, parent), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      vpiHandle children = vpi_iterate(vpiThread, parent);
      ASSERT_NE(children, nullptr);
      use = vpi_handle(vpiUse, children);
      ASSERT_NE(use, nullptr);
      EXPECT_EQ(vpi_compare_objects(parent, use), 1);
      EXPECT_EQ(vpi_release_handle(use), 1);
      unsigned childCount = 0;
      while (vpiHandle child = vpi_scan(children)) {
        ++childCount;
        EXPECT_EQ(vpi_compare_objects(child, parent), 0);
        unsigned matches = 0;
        for (vpiHandle original : probe.threads)
          matches += vpi_compare_objects(child, original);
        EXPECT_EQ(matches, 1u);
        EXPECT_EQ(vpi_iterate(vpiThread, child), nullptr);
        EXPECT_EQ(vpi_release_handle(child), 1);
      }
      EXPECT_EQ(childCount, 2u);

      vpiHandle killedSnapshot = vpi_iterate(vpiWaitingProcesses, object);
      vpiHandle finishedSnapshot = vpi_iterate(vpiWaitingProcesses, object);
      vpiHandle expiredUse = vpi_iterate(vpiThread, parent);
      vpiHandle weakSnapshot = vpi_iterate(vpiWaitingProcesses, object);
      ASSERT_NE(killedSnapshot, nullptr);
      ASSERT_NE(finishedSnapshot, nullptr);
      ASSERT_NE(expiredUse, nullptr);
      ASSERT_NE(weakSnapshot, nullptr);
      talos_rt_process_control_disposition disposition{};
      ASSERT_EQ(talos_rt_v1_process_control(context, probe.processTokens[1],
                                            TALOS_RT_PROCESS_CONTROL_KILL,
                                            &disposition),
                TALOS_RT_OK);
      unsigned remaining = 0, expired = 0;
      for (vpiHandle thread : probe.threads)
        expired += vpi_get(vpiType, thread) == vpiUndefined;
      EXPECT_EQ(expired, 1u);
      while (vpiHandle thread = vpi_scan(killedSnapshot)) {
        ++remaining;
        EXPECT_EQ(vpi_get(vpiType, thread), vpiThread);
        EXPECT_EQ(vpi_release_handle(thread), 1);
      }
      EXPECT_EQ(remaining, 2u);

      if (mailbox) {
        uint32_t message = 9, success = 0;
        ASSERT_EQ(talos_rt_v1_mailbox_try_put(lane, probe.object, &message,
                                              nullptr, &success),
                  TALOS_RT_OK);
        ASSERT_EQ(success, 1u);
      } else {
        ASSERT_EQ(talos_rt_v1_semaphore_put(probe.object, 2), TALOS_RT_OK);
      }
      talos_rt_v1_scheduler_notify(context);
      ASSERT_EQ(talos_rt_v1_scheduler_run(context), TALOS_RT_OK);
      EXPECT_EQ(probe.activeQueries, 2u);
      EXPECT_EQ(vpi_scan(finishedSnapshot), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      EXPECT_EQ(vpi_handle(vpiUse, expiredUse), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
      for (vpiHandle thread : probe.threads) {
        EXPECT_EQ(vpi_get(vpiType, thread), vpiUndefined);
        EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
        EXPECT_EQ(vpi_release_handle(thread), 0);
      }
      const uint64_t zero = 0;
      ASSERT_EQ(talos_rt_v1_design_write(context, storage, &zero, nullptr, 64),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &objectRoot), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
      EXPECT_EQ(vpi_scan(weakSnapshot), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
      EXPECT_EQ(vpi_get(vpiType, object), vpiUndefined);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
      talos_rt_gc_statistics_v1 statistics{};
      ASSERT_EQ(talos_rt_v1_gc_statistics(context, &statistics), TALOS_RT_OK);
      EXPECT_EQ(statistics.live_objects, 0u);
      EXPECT_EQ(vpi_release_handle(variable), 1);
      ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
      talos_rt_v1_context_destroy(context);
      activeThreadQueryProbe = nullptr;
    }
  }
}

TEST(VPI, IntValueSignExtendsNarrowSignedValues) {
  for (bool signedValue : {false, true}) {
    Fixture fixture;
    fixture.database = makeDatabase();
    constexpr uint64_t objectOffset = 240, typeOffset = 336;
    put64(fixture.database, objectOffset + 56, 9);
    put64(fixture.database, objectOffset + 64, 8);
    put64(fixture.database, typeOffset + 8, 9);
    put64(fixture.database, typeOffset + 16, 8);
    put32(fixture.database, typeOffset + 4,
          TALOS_RT_DESIGN_TYPE_SCALAR |
              ((TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_PACKED |
                (signedValue ? TALOS_RT_DESIGN_TYPE_SIGNED : 0))
               << 8));
    put64(fixture.database, 32, imageChecksum(fixture.database));
    fixture.execution.design_database = fixture.database.data();
    fixture.execution.design_database_size = fixture.database.size();
    talos_rt_context *context = nullptr;
    ASSERT_EQ(
        talos_rt_v1_context_create_for_design(&fixture.execution, &context),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
    char name[] = "top.value";
    vpiHandle value = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(vpi_get(vpiSigned, value), signedValue);
    talos_rt_design_cursor_v1 cursor{};
    ASSERT_EQ(talos_rt_v1_design_lookup(&fixture.execution,
                                        reinterpret_cast<const uint8_t *>(name),
                                        9, &cursor),
              TALOS_RT_OK);
    for (auto [bits, unknown, expected] :
         {std::tuple<uint64_t, uint64_t, int32_t>{510, 0,
                                                  signedValue ? -2 : 510},
          {2, 0, 2},
          {256, 256, 0}}) {
      ASSERT_EQ(talos_rt_v1_design_write(context, cursor, &bits, &unknown, 9),
                TALOS_RT_OK);
      s_vpi_value read{};
      read.format = vpiIntVal;
      vpi_get_value(value, &read);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      EXPECT_EQ(read.value.integer, expected);
    }
    EXPECT_EQ(vpi_release_handle(value), 1);
    talos_rt_v1_context_destroy(context);
  }
}

} // namespace
