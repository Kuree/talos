//===- BytecodeImageSerialization.cpp - Executable image emitter -------===//
//
// Serialize planned bytecode functions, instructions, constants, state
// descriptors, and connectivity into the canonical pointer-free ABI image.
//
//===----------------------------------------------------------------------===//

#include "BytecodeEncoding.h"
#include "BytecodePlan.h"
#include "BytecodeSerialization.h"

#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StrengthResolution.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/STLExtras.h"

#include <algorithm>
#include <cstddef>
#include <tuple>

using namespace mlir;

namespace talos::bytecode {

static uint32_t encodeResolution(sim::NetResolutionKind resolution,
                                 bool driver) {
  uint32_t value = static_cast<uint32_t>(resolution);
  return ((value & 3) << 1) | ((value & 12) << (driver ? 10 : 3));
}

static uint32_t encodeChargeStrength(std::optional<sim::Strength> strength) {
  if (!strength)
    return 0;
  switch (*strength) {
  case sim::Strength::Small:
    return 1;
  case sim::Strength::Medium:
    return 2;
  case sim::Strength::Large:
    return 3;
  default:
    llvm_unreachable("invalid trireg charge strength");
  }
}

SmallVector<uint8_t> serializeBytecodeImage(
    MutableArrayRef<FunctionPlan> plans, ArrayRef<Instruction> instructions,
    ArrayRef<OperandMap> operandMaps, ArrayRef<uint8_t> constants,
    ArrayRef<IntrinsicSignature> intrinsicSignatures,
    ArrayRef<IntrinsicSite> intrinsicSites,
    ArrayRef<CaptureRecord> captureRecords, const StateLayout &state) {
  using Header = talos_rt_design_bytecode_header_v1;
  SmallVector<uint8_t> serializedConstants(constants.begin(), constants.end());
  SmallVector<uint64_t> netDelayOffsets(state.netLayouts.size(), UINT64_MAX);
  SmallVector<bool> netDelayBitwise(state.netLayouts.size(), false);
  for (auto [index, net] : llvm::enumerate(state.netLayouts)) {
    bool anyDelay = llvm::any_of(net.propagationDelays,
                                 [](const auto &delay) { return delay; });
    if (!anyDelay)
      continue;
    alignTo(serializedConstants, 8);
    netDelayOffsets[index] = serializedConstants.size();
    bool uniform =
        !net.propagationDelays.empty() &&
        net.propagationDelays.front().has_value() &&
        llvm::all_of(net.propagationDelays, [&, &net = net](const auto &delay) {
          return delay == net.propagationDelays.front();
        });
    netDelayBitwise[index] = !uniform;
    if (uniform) {
      for (uint64_t delay : *net.propagationDelays.front())
        append64(serializedConstants, delay);
      continue;
    }
    for (const auto &triple : net.propagationDelays)
      for (unsigned transition = 0; transition != 3; ++transition)
        append64(serializedConstants,
                 triple ? (*triple)[transition] : UINT64_MAX);
  }
  SmallVector<uint8_t> output(TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE, 0);
  static constexpr char magic[] = TALOS_RT_DESIGN_BYTECODE_MAGIC;
  static_assert(sizeof(magic) == sizeof(Header::magic));
  std::copy(std::begin(magic), std::end(magic),
            output.begin() + offsetof(Header, magic));
  write32(output, offsetof(Header, version), TALOS_RT_VERSION);
  write32(output, offsetof(Header, reserved), 0);
  write32(output, offsetof(Header, header_size),
          TALOS_RT_DESIGN_BYTECODE_HEADER_SIZE);

  // Functions with equal bodies share one instruction range and one layout
  // range (two-tier B4: instances of one definition). Interned constants,
  // operand runs and sites and ordinal continuations make equal instances
  // encode equal bytes; only JUMP/BRANCH targets are absolute, so bodies are
  // compared with those relative to their start and the kept range is
  // rebased. Continuation records stay per function (ids are the cross-tier
  // ABI) and point into the shared range at the same relative positions.
  SmallVector<uint64_t> sharedWith(plans.size());
  SmallVector<uint64_t> bodyFirst(plans.size()), layoutFirst(plans.size());
  SmallVector<Instruction> code;
  uint64_t layoutCursor = 0;
  {
    auto relative = [&](const Instruction &instruction, uint64_t first) {
      Instruction copy = instruction;
      if (copy.opcode == Jump || copy.opcode == Branch)
        copy.immediate -= first;
      return copy;
    };
    auto sameInstruction = [](const Instruction &lhs, const Instruction &rhs) {
      return lhs.opcode == rhs.opcode && lhs.flags == rhs.flags &&
             lhs.destination == rhs.destination && lhs.source0 == rhs.source0 &&
             lhs.source1 == rhs.source1 && lhs.source2 == rhs.source2 &&
             lhs.auxiliary == rhs.auxiliary && lhs.immediate == rhs.immediate;
    };
    auto sameLayout = [](const Layout &lhs, const Layout &rhs) {
      return lhs.kind == rhs.kind && lhs.flags == rhs.flags &&
             lhs.width == rhs.width && lhs.offset == rhs.offset &&
             lhs.size == rhs.size && lhs.auxiliary == rhs.auxiliary;
    };
    auto sameBody = [&](const FunctionPlan &lhs, const FunctionPlan &rhs) {
      if (lhs.instructionCount != rhs.instructionCount ||
          lhs.layouts.size() != rhs.layouts.size())
        return false;
      for (uint64_t index = 0; index != lhs.instructionCount; ++index)
        if (!sameInstruction(
                relative(instructions[lhs.firstInstruction + index],
                         lhs.firstInstruction),
                relative(instructions[rhs.firstInstruction + index],
                         rhs.firstInstruction)))
          return false;
      return std::equal(lhs.layouts.begin(), lhs.layouts.end(),
                        rhs.layouts.begin(), sameLayout);
    };
    auto bodyHash = [&](const FunctionPlan &plan) {
      llvm::hash_code hash =
          llvm::hash_combine(plan.instructionCount, plan.layouts.size());
      for (uint64_t index = 0; index != plan.instructionCount; ++index) {
        Instruction instruction = relative(
            instructions[plan.firstInstruction + index], plan.firstInstruction);
        hash = llvm::hash_combine(hash, instruction.opcode, instruction.flags,
                                  instruction.destination, instruction.source0,
                                  instruction.source1, instruction.source2,
                                  instruction.auxiliary, instruction.immediate);
      }
      for (const Layout &layout : plan.layouts)
        hash = llvm::hash_combine(hash, layout.kind, layout.flags, layout.width,
                                  layout.offset, layout.size, layout.auxiliary);
      return static_cast<uint64_t>(hash);
    };
    llvm::DenseMap<uint64_t, SmallVector<uint64_t, 1>> bodies;
    for (auto [index, plan] : llvm::enumerate(plans)) {
      sharedWith[index] = index;
      auto &candidates = bodies[bodyHash(plan)];
      for (uint64_t candidate : candidates)
        if (sameBody(plans[candidate], plan)) {
          sharedWith[index] = candidate;
          break;
        }
      if (sharedWith[index] != index) {
        bodyFirst[index] = bodyFirst[sharedWith[index]];
        layoutFirst[index] = layoutFirst[sharedWith[index]];
        continue;
      }
      candidates.push_back(index);
      bodyFirst[index] = code.size();
      layoutFirst[index] = layoutCursor;
      layoutCursor += plan.layouts.size();
      for (uint64_t offset = 0; offset != plan.instructionCount; ++offset) {
        Instruction instruction =
            relative(instructions[plan.firstInstruction + offset],
                     plan.firstInstruction);
        if (instruction.opcode == Jump || instruction.opcode == Branch)
          instruction.immediate += bodyFirst[index];
        code.push_back(instruction);
      }
    }
  }

  alignTo(output, 8);
  uint64_t functionOffset = output.size();
  uint64_t continuationCursor = 0;
  for (auto [index, plan] : llvm::enumerate(plans)) {
    append64(output, plan.stableID);
    append64(output, plan.initialScheduleRank);
    append64(output, bodyFirst[index]);
    append64(output, plan.instructionCount);
    append64(output, layoutFirst[index]);
    append64(output, plan.layouts.size());
    append32(output, plan.function.getFunctionType().getNumInputs());
    append32(output, plan.function.getFunctionType().getNumResults());
    append64(output, plan.scratchSize);
    append64(output, plan.scratchAlignment);
    append64(output, continuationCursor);
    append64(output, plan.continuations.size());
    uint64_t functionFlags =
        (plan.function.getEntryKind() == sim::EntryKind::Function ||
         plan.function.getEntryKind() == sim::EntryKind::Observer)
            ? 0
            : (plan.frame->getFrameSize() << 1) |
                  TALOS_RT_DESIGN_FUNCTION_PROCESS;
    if (plan.function.getEntryKind() == sim::EntryKind::Final)
      functionFlags |= TALOS_RT_DESIGN_FUNCTION_FINAL;
    if (plan.saifReference)
      functionFlags |= TALOS_RT_DESIGN_FUNCTION_SAIF_REFERENCE;
    if ((functionFlags & TALOS_RT_DESIGN_FUNCTION_PROCESS) != 0) {
      uint32_t homeRegion =
          getRuntimeEventRegion(plan.function.getHomeRegion());
      if (homeRegion == UINT32_MAX) {
        plan.function.emitOpError("has no executable runtime home region");
        return {};
      }
      functionFlags |= TALOS_RT_DESIGN_FUNCTION_HOME(homeRegion);
    }
    append64(output, functionFlags);
    continuationCursor += plan.continuations.size();
  }
  // A register's layout record is its shape index and frame offset; the
  // shapes (kind, flags, width, size, auxiliary) are shared, in first-use
  // order (two-tier B4: BP's 637,587 registers have 507 shapes).
  using ShapeKey = std::tuple<uint8_t, uint8_t, uint32_t, uint64_t, uint64_t>;
  llvm::DenseMap<ShapeKey, uint32_t> shapeIndices;
  SmallVector<ShapeKey> shapes;
  alignTo(output, 8);
  uint64_t layoutOffset = output.size();
  for (auto [index, plan] : llvm::enumerate(plans)) {
    if (sharedWith[index] != index)
      continue;
    for (const Layout &layout : plan.layouts) {
      if (layout.offset > UINT32_MAX) {
        plan.function.emitOpError(
            "has a bytecode register beyond the 4 GiB frame-offset limit");
        return {};
      }
      ShapeKey key{layout.kind, layout.flags, layout.width, layout.size,
                   layout.auxiliary};
      auto [found, inserted] =
          shapeIndices.try_emplace(key, static_cast<uint32_t>(shapes.size()));
      if (inserted)
        shapes.push_back(key);
      append32(output, found->second);
      append32(output, static_cast<uint32_t>(layout.offset));
    }
  }
  alignTo(output, 8);
  uint64_t shapeOffset = output.size();
  for (const auto &[kind, flags, width, size, auxiliary] : shapes) {
    output.push_back(kind);
    output.push_back(flags);
    append16(output, 0);
    append32(output, width);
    append64(output, size);
    append64(output, auxiliary);
  }
  alignTo(output, 8);
  uint64_t codeOffset = output.size();
  // Compact code (two-tier B4): u32 byte offsets, then per instruction its
  // opcode byte, a mask of its nonzero fields and those fields as minimal
  // LEB128 (TALOS_RT_DESIGN_BYTECODE_COMPACT_CODE); 7 bytes on average
  // instead of 32.
  SmallVector<uint8_t> encoded;
  output.resize(output.size() + code.size() * 4, 0);
  for (auto [index, instruction] : llvm::enumerate(code)) {
    if (instruction.opcode > UINT8_MAX || encoded.size() > UINT32_MAX) {
      plans.front().function.emitOpError(
          "bytecode code table exceeds the compact encoding");
      return {};
    }
    write32(output, codeOffset + index * 4,
            static_cast<uint32_t>(encoded.size()));
    encoded.push_back(static_cast<uint8_t>(instruction.opcode));
    const uint64_t fields[7] = {instruction.flags,    instruction.destination,
                                instruction.source0,  instruction.source1,
                                instruction.source2,  instruction.auxiliary,
                                instruction.immediate};
    uint8_t mask = 0;
    for (unsigned bit = 0; bit != 7; ++bit)
      if (fields[bit])
        mask |= uint8_t{1} << bit;
    encoded.push_back(mask);
    for (uint64_t value : fields) {
      if (!value)
        continue;
      do {
        uint8_t byte = value & 0x7f;
        value >>= 7;
        encoded.push_back(value ? byte | 0x80 : byte);
      } while (value);
    }
  }
  if (encoded.size() > UINT32_MAX) {
    plans.front().function.emitOpError(
        "bytecode code table exceeds the compact encoding");
    return {};
  }
  llvm::append_range(output, encoded);
  uint64_t codeSize = output.size() - codeOffset;
  alignTo(output, 8);
  uint64_t operandOffset = output.size();
  for (const OperandMap &operand : operandMaps) {
    append32(output, operand.destination);
    append32(output, operand.source);
  }
  alignTo(output, 8);
  uint64_t constantOffset = output.size();
  llvm::append_range(output, serializedConstants);
  alignTo(output, 8);
  uint64_t continuationOffset = output.size();
  for (auto [index, plan] : llvm::enumerate(plans))
    for (const Continuation &continuation : plan.continuations) {
      append32(output, continuation.function);
      append32(output, continuation.id);
      // The same relative position in the (possibly shared) kept range.
      append64(output, continuation.instruction - plan.firstInstruction +
                           bodyFirst[index]);
      append32(output, continuation.scheduleRank);
      append32(output, 0);
    }
  alignTo(output, 8);
  uint64_t intrinsicOffset = output.size();
  for (const IntrinsicSignature &signature : intrinsicSignatures) {
    append32(output, signature.id);
    append32(output, signature.inputCount);
    append32(output, signature.outputCount);
    append32(output, signature.flags);
  }
  alignTo(output, 8);
  uint64_t siteOffset = output.size();
  for (const IntrinsicSite &site : intrinsicSites) {
    append32(output, site.intrinsic);
    append32(output, site.firstOperand);
    append32(output, site.inputCount);
    append32(output, site.outputCount);
  }
  alignTo(output, 8);
  uint64_t stateOffset = output.size();
  for (const CaptureRecord &capture : captureRecords) {
    append32(output, capture.function);
    append32(output, capture.argument);
    append64(output, capture.valueOffset);
    append64(output, capture.unknownOffset);
    append64(output, capture.planeSize);
  }
  uint64_t releaseRecords = state.releaseEpochs.size();
  for (const StateLayout::ReleaseEpoch &epoch : state.releaseEpochs) {
    append32(output, UINT32_MAX - 2);
    append32(output, epoch.owner ? 2 : epoch.reevaluated);
    append64(output, epoch.offset);
    append64(output, epoch.epochOffset);
    append64(output, epoch.width);
    if (!epoch.owner)
      continue;
    ++releaseRecords;
    append32(output, UINT32_MAX - 2);
    append32(output, 3);
    append64(output, *epoch.owner);
    append64(output, epoch.activeId);
    append64(output, 64);
  }
  // Static net descriptors precede drivers. They let a design-bound context
  // reproduce the native initial Z state even when a net has no drivers.
  for (auto [index, net] : llvm::enumerate(state.netLayouts)) {
    append32(output, UINT32_MAX - 1);
    bool delayed = netDelayOffsets[index] != UINT64_MAX;
    append32(output,
             (net.fourState ? 1u : 0u) |
                 encodeResolution(net.resolution, false) |
                 (net.userDefined ? talos::runtime::userDefinedNetFlag : 0) |
                 (delayed ? uint32_t{1} << 3 : 0) |
                 (netDelayBitwise[index] ? uint32_t{1} << 4 : 0) |
                 (encodeChargeStrength(net.chargeStrength) << 7) |
                 (net.chargeCapacity ? (*net.chargeCapacity + 1) << 16 : 0));
    append64(output, net.offset);
    append64(output, netDelayOffsets[index]);
    append64(output, net.width);
  }
  for (const StateLayout::Driver &driver : state.driverLayouts) {
    append32(output, UINT32_MAX);
    // Driver planes remain four-state even when the logical destination is
    // two-state, so Z release and contention are never inferred from a
    // previously published net value.
    // Zero strength codes remain reserved for legacy/default-strong records;
    // explicit codes are one greater than the Figure 28-2 scale position.
    uint32_t strength0 = static_cast<uint32_t>(driver.strength0) + 1;
    uint32_t strength1 = static_cast<uint32_t>(driver.strength1) + 1;
    append32(
        output,
        1u | encodeResolution(driver.resolution, true) | (strength0 << 3) |
            (strength1 << 7) |
            (driver.strengthBank == 1 ? uint32_t{1} << 11 : 0) |
            (driver.initialX ? TALOS_RT_DB_DRIVER_INITIAL_X : uint32_t{0}) |
            (driver.mirrorsNet ? TALOS_RT_DB_DRIVER_MIRRORS_NET : uint32_t{0}));
    append64(output, driver.offset + driver.drivenLow);
    append64(output, driver.netOffset + driver.drivenLow);
    append64(output, driver.drivenWidth);
  }
  alignTo(output, 8);
  uint64_t connectivityOffset = output.size();
  for (const StateLayout::Connection &connection : state.connections) {
    append64(output, connection.lhsOffset);
    append64(output, connection.rhsOffset);
    append64(output, connection.width);
    output.push_back(static_cast<uint8_t>(connection.lhsResolution));
    output.push_back(static_cast<uint8_t>(connection.rhsResolution));
    output.push_back(
        (connection.rhsReversed ? 1 : 0) | (connection.hasDominance ? 2 : 0) |
        (connection.rhsDominates ? 4 : 0) | (connection.passSwitchId ? 8 : 0) |
        (connection.passResistive ? 16 : 0) |
        (connection.passControlled ? 32 : 0) |
        (connection.passDirected ? 2 : 0) |
        (connection.passDirected && connection.passRhsToLhs ? 4 : 0) |
        (connection.passDelayed ? 64 : 0));
    output.push_back(0);
    append32(output, connection.passSwitchId);
  }

  write64(output, offsetof(Header, image_size), output.size());
  write64(output, offsetof(Header, function_offset), functionOffset);
  write64(output, offsetof(Header, function_count), plans.size());
  write64(output, offsetof(Header, layout_offset), layoutOffset);
  write64(output, offsetof(Header, layout_count), layoutCursor);
  write64(output, offsetof(Header, code_offset), codeOffset);
  write64(output, offsetof(Header, instruction_count), code.size());
  write32(output, offsetof(Header, flags),
          TALOS_RT_DESIGN_BYTECODE_COMPACT_CODE);
  write64(output, offsetof(Header, operand_offset), operandOffset);
  write64(output, offsetof(Header, operand_count), operandMaps.size());
  write64(output, offsetof(Header, constant_offset), constantOffset);
  write64(output, offsetof(Header, constant_size), serializedConstants.size());
  write64(output, offsetof(Header, continuation_offset), continuationOffset);
  write64(output, offsetof(Header, continuation_count), continuationCursor);
  write64(output, offsetof(Header, intrinsic_offset), intrinsicOffset);
  write64(output, offsetof(Header, intrinsic_count),
          intrinsicSignatures.size());
  write64(output, offsetof(Header, site_offset), siteOffset);
  write64(output, offsetof(Header, site_count), intrinsicSites.size());
  write64(output, offsetof(Header, state_offset), stateOffset);
  write64(output, offsetof(Header, state_count),
          captureRecords.size() + releaseRecords + state.netLayouts.size() +
              state.driverLayouts.size());
  write64(output, offsetof(Header, connectivity_offset), connectivityOffset);
  write64(output, offsetof(Header, connectivity_count),
          state.connections.size());
  write64(output, offsetof(Header, shape_offset), shapeOffset);
  write64(output, offsetof(Header, shape_count), shapes.size());
  write64(output, offsetof(Header, code_size), codeSize);
  write64(output, offsetof(Header, checksum),
          checksum(output, offsetof(Header, checksum)));
  return output;
}

} // namespace talos::bytecode
