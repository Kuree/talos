//===- GeneratedVPIStaticArraysTest.cpp - Static array VPI tests --------===//

#include "../lib/RuntimeInternal.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"

#include "GeneratedSymbol.h"
#include "sv_vpi_user.h"
#include "vpi_user.h"
#include "gtest/gtest.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

extern "C" const talos_rt_process_descriptor_v1 staticArraysDescriptor asm(
    TALOS_TEST_SYMBOL("static_arrays_process.__talos_process_descriptor"));

namespace {

uint16_t get16(const std::vector<uint8_t> &bytes, size_t offset) {
  return uint16_t{bytes[offset]} | (uint16_t{bytes[offset + 1]} << 8);
}

uint32_t get32(const std::vector<uint8_t> &bytes, size_t offset) {
  uint32_t value = 0;
  for (unsigned byte = 0; byte != 4; ++byte)
    value |= uint32_t{bytes[offset + byte]} << (byte * 8);
  return value;
}

uint64_t get64(const std::vector<uint8_t> &bytes, size_t offset) {
  uint64_t value = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    value |= uint64_t{bytes[offset + byte]} << (byte * 8);
  return value;
}

void put32(std::vector<uint8_t> &bytes, size_t offset, uint32_t value) {
  for (unsigned byte = 0; byte != 4; ++byte)
    bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8));
}

void put64(std::vector<uint8_t> &bytes, size_t offset, uint64_t value) {
  for (unsigned byte = 0; byte != 8; ++byte)
    bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8));
}

uint64_t imageChecksum(const std::vector<uint8_t> &bytes) {
  uint64_t hash = talos_stable_image_checksum(bytes.data(), bytes.size(), 32);
  return hash;
}

struct MutableStaticArraysImage {
  std::vector<uint8_t> bytes;
  talos_rt_execution_descriptor_v1 execution;

  MutableStaticArraysImage()
      : bytes(staticArraysDescriptor.execution->design_database,
              staticArraysDescriptor.execution->design_database +
                  staticArraysDescriptor.execution->design_database_size),
        execution(*staticArraysDescriptor.execution) {
    execution.design_database = bytes.data();
  }

  void seal() { put64(bytes, 32, imageChecksum(bytes)); }

  talos_rt_execution_descriptor_v1 reflectionExecution() const {
    talos_rt_execution_descriptor_v1 result{};
    result.version = TALOS_RT_VERSION;
    result.flags =
        TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE | TALOS_RT_EXECUTION_VPI_READ;
    result.design_database = bytes.data();
    result.design_database_size = bytes.size();
    result.state_bit_count = execution.state_bit_count;
    return result;
  }
};

struct VPIContext {
  talos_rt_context *context = nullptr;

  void start(const talos_rt_execution_descriptor_v1 *execution =
                 staticArraysDescriptor.execution) {
    ASSERT_NE(execution, nullptr);
    ASSERT_EQ(execution->flags &
                  (TALOS_RT_EXECUTION_VPI_READ | TALOS_RT_EXECUTION_VPI_WRITE),
              TALOS_RT_EXECUTION_VPI_READ);
    ASSERT_EQ(talos_rt_v1_design_validate(execution), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_context_create_for_design(execution, &context),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  }

  ~VPIContext() {
    if (context)
      talos_rt_v1_context_destroy(context);
  }
};

int64_t integerValue(vpiHandle handle) {
  s_vpi_value value{};
  value.format = vpiIntVal;
  vpi_get_value(handle, &value);
  return value.value.integer;
}

std::vector<std::string> scanNames(vpiHandle iterator) {
  std::vector<std::string> names;
  for (vpiHandle item = vpi_scan(iterator); item; item = vpi_scan(iterator)) {
    const char *name =
        reinterpret_cast<const char *>(vpi_get_str(vpiFullName, item));
    EXPECT_NE(name, nullptr);
    if (name)
      names.emplace_back(name);
    EXPECT_EQ(vpi_release_handle(item), 1);
  }
  return names;
}

std::vector<std::array<int64_t, 2>> scanRanges(vpiHandle object) {
  std::vector<std::array<int64_t, 2>> ranges;
  vpiHandle iterator = vpi_iterate(vpiRange, object);
  if (!iterator)
    return ranges;
  for (vpiHandle range = vpi_scan(iterator); range;
       range = vpi_scan(iterator)) {
    vpiHandle left = vpi_handle(vpiLeftRange, range);
    vpiHandle right = vpi_handle(vpiRightRange, range);
    EXPECT_NE(left, nullptr);
    EXPECT_NE(right, nullptr);
    if (left && right)
      ranges.push_back({integerValue(left), integerValue(right)});
    if (left) {
      EXPECT_EQ(vpi_release_handle(left), 1);
    }
    if (right) {
      EXPECT_EQ(vpi_release_handle(right), 1);
    }
    EXPECT_EQ(vpi_release_handle(range), 1);
  }
  return ranges;
}

TEST(GeneratedVPIStaticArrays, TraversesSpecificAndGenericInstanceRelations) {
  VPIContext fixture;
  fixture.start();

  char name[] = "top.m";
  vpiHandle array = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(array, nullptr);
  EXPECT_EQ(vpi_get(vpiType, array), vpiModuleArray);
  EXPECT_EQ(vpi_get(vpiSize, array), 4);

  constexpr std::array<const char *, 4> expected{"top.m[1][-1]", "top.m[1][0]",
                                                 "top.m[0][-1]", "top.m[0][0]"};
  for (PLI_INT32 selector : {vpiModule, vpiInstance}) {
    vpiHandle iterator = vpi_iterate(selector, array);
    ASSERT_NE(iterator, nullptr) << selector;
    EXPECT_EQ(scanNames(iterator),
              (std::vector<std::string>(expected.begin(), expected.end())));
  }

  vpiHandle partial = vpi_handle_by_index(array, 1);
  ASSERT_NE(partial, nullptr);
  EXPECT_EQ(vpi_get(vpiType, partial), vpiModuleArray);
  EXPECT_EQ(vpi_get(vpiSize, partial), 2);
  EXPECT_STREQ(vpi_get_str(vpiFullName, partial), "top.m[1]");
  for (PLI_INT32 selector : {vpiModule, vpiInstance}) {
    vpiHandle iterator = vpi_iterate(selector, partial);
    ASSERT_NE(iterator, nullptr) << selector;
    EXPECT_EQ(scanNames(iterator),
              (std::vector<std::string>{"top.m[1][-1]", "top.m[1][0]"}));
  }

  EXPECT_EQ(vpi_release_handle(partial), 1);
  EXPECT_EQ(vpi_release_handle(array), 1);
}

TEST(GeneratedVPIStaticArrays,
     ResolvesPartialRelationArraySelectionsByHierarchicalName) {
  VPIContext fixture;
  fixture.start();

  struct Case {
    const char *arrayName;
    const char *partialName;
    PLI_INT32 index;
    PLI_INT32 partialType;
    PLI_INT32 childSelector;
    std::array<int64_t, 2> remainingRange;
    std::vector<std::string> children;
  };
  const Case cases[]{
      {"top.m",
       "top.m[1]",
       1,
       vpiModuleArray,
       vpiModule,
       {-1, 0},
       {"top.m[1][-1]", "top.m[1][0]"}},
      {"top.events",
       "top.events[0]",
       0,
       vpiNamedEventArray,
       vpiNamedEvent,
       {-1, 0},
       {"top.events[0][-1]", "top.events[0][0]"}},
  };
  for (const Case &item : cases) {
    std::vector<char> arrayName(
        item.arrayName, item.arrayName + std::strlen(item.arrayName) + 1);
    std::vector<char> partialName(
        item.partialName, item.partialName + std::strlen(item.partialName) + 1);
    vpiHandle array = vpi_handle_by_name(arrayName.data(), nullptr);
    ASSERT_NE(array, nullptr);
    vpiHandle indexed = vpi_handle_by_index(array, item.index);
    vpiHandle named = vpi_handle_by_name(partialName.data(), nullptr);
    ASSERT_NE(indexed, nullptr);
    ASSERT_NE(named, nullptr);
    EXPECT_EQ(vpi_compare_objects(named, indexed), 1);
    EXPECT_EQ(vpi_get(vpiType, named), item.partialType);
    EXPECT_EQ(vpi_get(vpiSize, named), vpi_get(vpiSize, indexed));
    EXPECT_STREQ(vpi_get_str(vpiFullName, named), item.partialName);
    EXPECT_EQ(scanRanges(named),
              (std::vector<std::array<int64_t, 2>>{item.remainingRange}));
    vpiHandle children = vpi_iterate(item.childSelector, named);
    ASSERT_NE(children, nullptr);
    EXPECT_EQ(scanNames(children), item.children);
    EXPECT_EQ(vpi_release_handle(named), 1);
    EXPECT_EQ(vpi_release_handle(indexed), 1);
    EXPECT_EQ(vpi_release_handle(array), 1);
  }

  char topName[] = "top";
  char relativeName[] = "m[1]";
  char absoluteName[] = "$root.top.m[1]";
  char arrayName[] = "top.m";
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  vpiHandle array = vpi_handle_by_name(arrayName, nullptr);
  ASSERT_NE(top, nullptr);
  ASSERT_NE(array, nullptr);
  vpiHandle expected = vpi_handle_by_index(array, 1);
  vpiHandle relative = vpi_handle_by_name(relativeName, top);
  vpiHandle absolute = vpi_handle_by_name(absoluteName, top);
  ASSERT_NE(expected, nullptr);
  ASSERT_NE(relative, nullptr);
  ASSERT_NE(absolute, nullptr);
  EXPECT_EQ(vpi_compare_objects(relative, expected), 1);
  EXPECT_EQ(vpi_compare_objects(absolute, expected), 1);
  EXPECT_EQ(vpi_release_handle(absolute), 1);
  EXPECT_EQ(vpi_release_handle(relative), 1);
  EXPECT_EQ(vpi_release_handle(expected), 1);
  EXPECT_EQ(vpi_release_handle(array), 1);
  EXPECT_EQ(vpi_release_handle(top), 1);
}

TEST(GeneratedVPIStaticArrays, TraversesRangesAndPreservesIteratorUse) {
  VPIContext fixture;
  fixture.start();

  char name[] = "top.m";
  vpiHandle array = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(array, nullptr);
  vpiHandle ranges = vpi_iterate(vpiRange, array);
  ASSERT_NE(ranges, nullptr);
  EXPECT_EQ(vpi_release_handle(array), 1);

  vpiHandle use = vpi_handle(vpiUse, ranges);
  ASSERT_NE(use, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, use), "top.m");
  EXPECT_EQ(vpi_release_handle(use), 1);

  constexpr std::array<std::array<int64_t, 2>, 2> expected{
      {{{1, 0}}, {{-1, 0}}}};
  for (const auto &bounds : expected) {
    vpiHandle range = vpi_scan(ranges);
    ASSERT_NE(range, nullptr);
    vpiHandle left = vpi_handle(vpiLeftRange, range);
    vpiHandle right = vpi_handle(vpiRightRange, range);
    ASSERT_NE(left, nullptr);
    ASSERT_NE(right, nullptr);
    EXPECT_EQ(integerValue(left), bounds[0]);
    EXPECT_EQ(integerValue(right), bounds[1]);
    EXPECT_EQ(vpi_release_handle(left), 1);
    EXPECT_EQ(vpi_release_handle(right), 1);
    EXPECT_EQ(vpi_release_handle(range), 1);
  }
  EXPECT_EQ(vpi_scan(ranges), nullptr);

  array = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(array, nullptr);
  vpiHandle partial = vpi_handle_by_index(array, 0);
  ASSERT_NE(partial, nullptr);
  vpiHandle partialRanges = vpi_iterate(vpiRange, partial);
  ASSERT_NE(partialRanges, nullptr);
  vpiHandle elements = vpi_iterate(vpiInstance, partial);
  ASSERT_NE(elements, nullptr);
  EXPECT_EQ(vpi_release_handle(partial), 1);
  EXPECT_EQ(vpi_release_handle(array), 1);

  use = vpi_handle(vpiUse, partialRanges);
  ASSERT_NE(use, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, use), "top.m[0]");
  EXPECT_EQ(vpi_release_handle(use), 1);
  vpiHandle range = vpi_scan(partialRanges);
  ASSERT_NE(range, nullptr);
  vpiHandle left = vpi_handle(vpiLeftRange, range);
  vpiHandle right = vpi_handle(vpiRightRange, range);
  ASSERT_NE(left, nullptr);
  ASSERT_NE(right, nullptr);
  EXPECT_EQ(integerValue(left), -1);
  EXPECT_EQ(integerValue(right), 0);
  EXPECT_EQ(vpi_release_handle(left), 1);
  EXPECT_EQ(vpi_release_handle(right), 1);
  EXPECT_EQ(vpi_release_handle(range), 1);
  EXPECT_EQ(vpi_scan(partialRanges), nullptr);

  use = vpi_handle(vpiUse, elements);
  ASSERT_NE(use, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, use), "top.m[0]");
  EXPECT_EQ(vpi_release_handle(use), 1);
  EXPECT_EQ(scanNames(elements),
            (std::vector<std::string>{"top.m[0][-1]", "top.m[0][0]"}));
}

TEST(GeneratedVPIStaticArrays, ResolvesTerminalIdentityAndReverseIndices) {
  VPIContext fixture;
  fixture.start();

  char arrayName[] = "top.m";
  char memberName[] = "top.m[0][-1]";
  vpiHandle array = vpi_handle_by_name(arrayName, nullptr);
  vpiHandle named = vpi_handle_by_name(memberName, nullptr);
  ASSERT_NE(array, nullptr);
  ASSERT_NE(named, nullptr);
  PLI_INT32 indices[]{0, -1};
  vpiHandle selected = vpi_handle_by_multi_index(array, 2, indices);
  ASSERT_NE(selected, nullptr);
  EXPECT_EQ(vpi_get(vpiType, selected), vpiModule);
  EXPECT_EQ(vpi_compare_objects(named, selected), 1);
  EXPECT_EQ(vpi_get(vpiArrayMember, selected), 1);

  char topName[] = "top";
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(top, nullptr);
  vpiHandle instance = vpi_handle(vpiInstance, selected);
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(vpi_compare_objects(top, instance), 1);
  EXPECT_EQ(vpi_release_handle(instance), 1);

  vpiHandle containing = vpi_handle(vpiModuleArray, selected);
  ASSERT_NE(containing, nullptr);
  EXPECT_EQ(vpi_compare_objects(array, containing), 1);
  EXPECT_EQ(vpi_release_handle(containing), 1);
  containing = vpi_handle(vpiInstanceArray, selected);
  ASSERT_NE(containing, nullptr);
  EXPECT_EQ(vpi_compare_objects(array, containing), 1);
  EXPECT_EQ(vpi_release_handle(containing), 1);
  EXPECT_EQ(vpi_handle(vpiTypespec, array), nullptr);

  vpiHandle index = vpi_handle(vpiIndex, selected);
  ASSERT_NE(index, nullptr);
  EXPECT_EQ(integerValue(index), -1);
  EXPECT_EQ(vpi_release_handle(index), 1);
  // Module instances expose their final source index through vpi_handle;
  // unlike named events, IEEE 1800 does not define vpi_iterate(vpiIndex).
  EXPECT_EQ(vpi_iterate(vpiIndex, selected), nullptr);

  vpiHandle outer = vpi_handle_by_index(array, 1);
  ASSERT_NE(outer, nullptr);
  vpiHandle chained = vpi_handle_by_index(outer, 0);
  ASSERT_NE(chained, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, chained), "top.m[1][0]");
  EXPECT_EQ(vpi_release_handle(chained), 1);
  EXPECT_EQ(vpi_release_handle(outer), 1);
  EXPECT_EQ(vpi_handle_by_index(array, 2), nullptr);
  EXPECT_EQ(vpi_handle_by_multi_index(array, 0, indices), nullptr);
  PLI_INT32 tooMany[]{1, -1, 0};
  EXPECT_EQ(vpi_handle_by_multi_index(array, 3, tooMany), nullptr);

  EXPECT_EQ(vpi_release_handle(top), 1);
  EXPECT_EQ(vpi_release_handle(selected), 1);
  EXPECT_EQ(vpi_release_handle(named), 1);
  EXPECT_EQ(vpi_release_handle(array), 1);
}

TEST(GeneratedVPIStaticArrays, ContextTeardownOwnsOutstandingQueryHandles) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.m";
  vpiHandle array = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(array, nullptr);
  ASSERT_NE(vpi_handle_by_index(array, 1), nullptr);
  ASSERT_NE(vpi_iterate(vpiInstance, array), nullptr);
  ASSERT_NE(vpi_iterate(vpiRange, array), nullptr);
  talos_rt_v1_context_destroy(fixture.context);
  fixture.context = nullptr;
}

TEST(GeneratedVPIStaticArrays, TraversesInterfaceAndProgramArrayAliases) {
  VPIContext fixture;
  fixture.start();

  struct Case {
    const char *arrayName;
    const char *memberName;
    PLI_INT32 index;
    PLI_INT32 arrayType;
    PLI_INT32 memberType;
    PLI_INT32 elementSelector;
  };
  constexpr Case cases[]{
      {"top.i", "top.i[2]", 2, vpiInterfaceArray, vpiInterface, vpiInterface},
      {"top.p", "top.p[-2]", -2, vpiProgramArray, vpiProgram, vpiProgram}};
  for (const Case &item : cases) {
    std::vector<char> arrayName(
        item.arrayName, item.arrayName + std::strlen(item.arrayName) + 1);
    vpiHandle array = vpi_handle_by_name(arrayName.data(), nullptr);
    ASSERT_NE(array, nullptr);
    EXPECT_EQ(vpi_get(vpiType, array), item.arrayType);
    EXPECT_EQ(vpi_get(vpiSize, array), 1);
    for (PLI_INT32 selector : {item.elementSelector, vpiInstance}) {
      vpiHandle iterator = vpi_iterate(selector, array);
      ASSERT_NE(iterator, nullptr) << item.arrayName << ": " << selector;
      EXPECT_EQ(scanNames(iterator),
                (std::vector<std::string>{item.memberName}));
    }
    vpiHandle member = vpi_handle_by_index(array, item.index);
    ASSERT_NE(member, nullptr);
    EXPECT_EQ(vpi_get(vpiType, member), item.memberType);
    vpiHandle index = vpi_handle(vpiIndex, member);
    ASSERT_NE(index, nullptr);
    EXPECT_EQ(integerValue(index), item.index);
    EXPECT_EQ(vpi_release_handle(index), 1);
    EXPECT_EQ(vpi_handle(item.arrayType, member), nullptr);
    vpiHandle containing = vpi_handle(vpiInstanceArray, member);
    ASSERT_NE(containing, nullptr) << item.arrayName;
    EXPECT_EQ(vpi_compare_objects(array, containing), 1);
    EXPECT_EQ(vpi_release_handle(containing), 1);
    EXPECT_EQ(vpi_handle(vpiTypespec, array), nullptr);
    EXPECT_EQ(vpi_release_handle(member), 1);
    EXPECT_EQ(vpi_release_handle(array), 1);
  }
}

TEST(GeneratedVPIStaticArrays, TraversesPrimitiveArraysAndLexicalModules) {
  VPIContext fixture;
  fixture.start();

  char topName[] = "top";
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(top, nullptr);
  EXPECT_EQ(scanNames(vpi_iterate(vpiPrimitive, top)),
            (std::vector<std::string>{"top.gate", "top.switch", "top.udp"}));
  EXPECT_EQ(scanNames(vpi_iterate(vpiPrimitiveArray, top)),
            (std::vector<std::string>{"top.ga", "top.sa", "top.ua"}));
  for (const auto &[name, expectedSize] :
       std::array<std::pair<const char *, PLI_INT32>, 3>{
           {{"top.gate", 2}, {"top.switch", 3}, {"top.udp", 4}}}) {
    std::vector<char> mutableName(name, name + std::strlen(name) + 1);
    vpiHandle primitive = vpi_handle_by_name(mutableName.data(), nullptr);
    ASSERT_NE(primitive, nullptr);
    EXPECT_EQ(vpi_get(vpiSize, primitive), expectedSize);
    EXPECT_EQ(vpi_get(vpiArrayMember, primitive), 0);
    EXPECT_EQ(vpi_handle(vpiIndex, primitive), nullptr);
    EXPECT_EQ(vpi_release_handle(primitive), 1);
  }

  struct Case {
    const char *arrayName;
    const char *memberName;
    PLI_INT32 index;
    PLI_INT32 arrayType;
    PLI_INT32 memberType;
    PLI_INT32 inputCount;
  };
  constexpr Case cases[]{
      {"top.ga", "top.ga[3]", 3, vpiGateArray, vpiGate, 1},
      {"top.sa", "top.sa[-1]", -1, vpiSwitchArray, vpiSwitch, 2},
      {"top.ua", "top.ua[9]", 9, vpiUdpArray, vpiUdp, 3}};
  for (const Case &item : cases) {
    std::vector<char> arrayName(
        item.arrayName, item.arrayName + std::strlen(item.arrayName) + 1);
    vpiHandle array = vpi_handle_by_name(arrayName.data(), nullptr);
    ASSERT_NE(array, nullptr);
    EXPECT_EQ(vpi_get(vpiType, array), item.arrayType);
    EXPECT_EQ(vpi_get(vpiSize, array), 1);
    EXPECT_EQ(scanNames(vpi_iterate(vpiPrimitive, array)),
              (std::vector<std::string>{item.memberName}));
    vpiHandle member = vpi_handle_by_index(array, item.index);
    ASSERT_NE(member, nullptr);
    EXPECT_EQ(vpi_get(vpiType, member), item.memberType);
    EXPECT_EQ(vpi_get(vpiSize, member), item.inputCount);
    EXPECT_EQ(vpi_get(vpiArrayMember, member), 1);
    vpiHandle containing = vpi_handle(vpiPrimitiveArray, member);
    ASSERT_NE(containing, nullptr);
    EXPECT_EQ(vpi_compare_objects(array, containing), 1);
    EXPECT_EQ(vpi_release_handle(containing), 1);
    vpiHandle index = vpi_handle(vpiIndex, member);
    ASSERT_NE(index, nullptr);
    EXPECT_EQ(integerValue(index), item.index);
    EXPECT_EQ(vpi_release_handle(index), 1);
    vpiHandle module = vpi_handle(vpiModule, member);
    ASSERT_NE(module, nullptr);
    EXPECT_EQ(vpi_compare_objects(top, module), 1);
    EXPECT_EQ(vpi_release_handle(module), 1);
    EXPECT_EQ(vpi_handle(vpiTypespec, array), nullptr);
    EXPECT_EQ(vpi_release_handle(member), 1);
    EXPECT_EQ(vpi_release_handle(array), 1);
  }
  EXPECT_EQ(vpi_release_handle(top), 1);
}

TEST(GeneratedVPIStaticArrays, DiscoversDistinctUnnamedPrimitives) {
  VPIContext fixture;
  fixture.start();

  // IEEE 1800-2023 28.3 and 37.35. Even without names, each gate has
  // its own identity and is discoverable through its enclosing scope.
  char scopeName[] = "top.conditional";
  char moduleName[] = "top";
  vpiHandle scope = vpi_handle_by_name(scopeName, nullptr);
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  ASSERT_NE(scope, nullptr);
  ASSERT_NE(module, nullptr);
  vpiHandle iterator = vpi_iterate(vpiPrimitive, scope);
  ASSERT_NE(iterator, nullptr);
  std::array<vpiHandle, 2> primitives{};
  for (auto &primitive : primitives) {
    primitive = vpi_scan(iterator);
    ASSERT_NE(primitive, nullptr);
    EXPECT_EQ(vpi_get(vpiType, primitive), vpiGate);
    EXPECT_EQ(vpi_get(vpiSize, primitive), 2);
    EXPECT_EQ(vpi_get_str(vpiName, primitive), nullptr);
    EXPECT_EQ(vpi_get_str(vpiFullName, primitive), nullptr);
    EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiModule, primitive), module), 1);
  }
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  EXPECT_EQ(vpi_compare_objects(primitives[0], primitives[1]), 0);
  EXPECT_NE(vpi_get(vpiLineNo, primitives[0]),
            vpi_get(vpiLineNo, primitives[1]));
  char empty[] = "";
  EXPECT_EQ(vpi_handle_by_name(empty, nullptr), nullptr);
}

TEST(GeneratedVPIStaticArrays, RejectsUnnamedPrimitiveArrayMember) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  uint64_t emptyName = 0;
  for (uint64_t index = 0; index != header.getObjectCount(); ++index) {
    ObjectView object(image.bytes.data() + header.getObjectOffset() +
                      index * ObjectLayout.size);
    if (object.getKindAndVPIKind() >> 16 == vpiGate &&
        image.bytes[object.getName()] == 0) {
      emptyName = object.getName();
      break;
    }
  }
  ASSERT_NE(emptyName, 0u);

  const uint64_t indexCount = header.getIndexCount();
  bool removedName = false;
  for (uint64_t index = 0; index != indexCount; ++index) {
    uint64_t offset = header.getIndexOffset() + index * IndexLayout.size;
    IndexView row(image.bytes.data() + offset);
    const auto *name =
        reinterpret_cast<const char *>(image.bytes.data() + row.getName());
    if (std::strcmp(name, "top.ga[3]") != 0)
      continue;
    ObjectWriter(image.bytes.data() + row.getRecord()).setName(emptyName);
    std::move(image.bytes.begin() + offset + IndexLayout.size,
              image.bytes.begin() + header.getIndexOffset() +
                  indexCount * IndexLayout.size,
              image.bytes.begin() + offset);
    HeaderWriter(image.bytes.data()).setIndexCount(indexCount - 1);
    removedName = true;
    break;
  }
  ASSERT_TRUE(removedName);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, TraversesNamedEventArraysAndEventTypespecs) {
  VPIContext fixture;
  fixture.start();

  char arrayName[] = "top.events";
  char memberName[] = "top.events[1][-1]";
  vpiHandle array = vpi_handle_by_name(arrayName, nullptr);
  ASSERT_NE(array, nullptr);
  char topName[] = "top";
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(top, nullptr);
  EXPECT_EQ(scanNames(vpi_iterate(vpiNamedEvent, top)),
            (std::vector<std::string>{"top.event"}));
  EXPECT_EQ(scanNames(vpi_iterate(vpiNamedEventArray, top)),
            (std::vector<std::string>{"top.events"}));
  char scalarName[] = "top.event";
  vpiHandle scalar = vpi_handle_by_name(scalarName, nullptr);
  ASSERT_NE(scalar, nullptr);
  EXPECT_EQ(vpi_get(vpiAutomatic, scalar), 0);
  EXPECT_EQ(vpi_get(vpiAutomatic, array), 0);
  EXPECT_EQ(vpi_get(vpiArrayMember, scalar), 0);
  EXPECT_EQ(vpi_iterate(vpiIndex, scalar), nullptr);
  EXPECT_EQ(vpi_get(vpiSize, array), vpiUndefined);
  EXPECT_EQ(
      scanNames(vpi_iterate(vpiNamedEvent, array)),
      (std::vector<std::string>{"top.events[1][-1]", "top.events[1][0]",
                                "top.events[0][-1]", "top.events[0][0]"}));
  PLI_INT32 indices[]{1, -1};
  vpiHandle selected = vpi_handle_by_multi_index(array, 2, indices);
  vpiHandle named = vpi_handle_by_name(memberName, nullptr);
  ASSERT_NE(selected, nullptr);
  ASSERT_NE(named, nullptr);
  EXPECT_EQ(vpi_get(vpiAutomatic, selected), 0);
  EXPECT_EQ(vpi_get(vpiAutomatic, named), 0);
  EXPECT_EQ(vpi_compare_objects(selected, named), 1);
  EXPECT_EQ(vpi_get(vpiArrayMember, selected), 1);
  vpiHandle parent = vpi_handle(vpiParent, selected);
  ASSERT_NE(parent, nullptr);
  EXPECT_EQ(vpi_compare_objects(parent, array), 1);
  EXPECT_EQ(vpi_release_handle(parent), 1);
  for (PLI_INT32 selector : {vpiModule, vpiInstance}) {
    vpiHandle enclosing = vpi_handle(selector, selected);
    ASSERT_NE(enclosing, nullptr) << selector;
    EXPECT_EQ(vpi_compare_objects(enclosing, top), 1);
    EXPECT_EQ(vpi_release_handle(enclosing), 1);
  }

  vpiHandle partial = vpi_handle_by_index(array, 0);
  ASSERT_NE(partial, nullptr);
  EXPECT_EQ(vpi_get(vpiType, partial), vpiNamedEventArray);
  EXPECT_EQ(vpi_get(vpiAutomatic, partial), 0);
  EXPECT_STREQ(vpi_get_str(vpiFullName, partial), "top.events[0]");
  vpiHandle partialTypespec = vpi_handle(vpiTypespec, partial);
  ASSERT_NE(partialTypespec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, partialTypespec), vpiArrayTypespec);
  EXPECT_EQ(vpi_release_handle(partialTypespec), 1);
  EXPECT_EQ(vpi_release_handle(partial), 1);

  vpiHandle arrayTypespec = vpi_handle(vpiTypespec, array);
  ASSERT_NE(arrayTypespec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, arrayTypespec), vpiArrayTypespec);
  vpiHandle elementTypespec = vpi_handle(vpiElemTypespec, arrayTypespec);
  ASSERT_NE(elementTypespec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, elementTypespec), vpiArrayTypespec);
  vpiHandle eventTypespec = vpi_handle(vpiElemTypespec, elementTypespec);
  ASSERT_NE(eventTypespec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, eventTypespec), vpiEventTypespec);
  vpiHandle selectedTypespec = vpi_handle(vpiTypespec, selected);
  ASSERT_NE(selectedTypespec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, selectedTypespec), vpiEventTypespec);

  vpiHandle indexIterator = vpi_iterate(vpiIndex, selected);
  ASSERT_NE(indexIterator, nullptr);
  vpiHandle inner = vpi_scan(indexIterator);
  vpiHandle outer = vpi_scan(indexIterator);
  ASSERT_NE(inner, nullptr);
  ASSERT_NE(outer, nullptr);
  EXPECT_EQ(integerValue(inner), -1);
  EXPECT_EQ(integerValue(outer), 1);
  EXPECT_EQ(vpi_scan(indexIterator), nullptr);
  EXPECT_EQ(vpi_release_handle(inner), 1);
  EXPECT_EQ(vpi_release_handle(outer), 1);

  EXPECT_EQ(vpi_release_handle(selectedTypespec), 1);
  EXPECT_EQ(vpi_release_handle(eventTypespec), 1);
  EXPECT_EQ(vpi_release_handle(elementTypespec), 1);
  EXPECT_EQ(vpi_release_handle(arrayTypespec), 1);
  EXPECT_EQ(vpi_release_handle(named), 1);
  EXPECT_EQ(vpi_release_handle(selected), 1);
  EXPECT_EQ(vpi_release_handle(array), 1);
  EXPECT_EQ(vpi_release_handle(scalar), 1);
  EXPECT_EQ(vpi_release_handle(top), 1);
}

TEST(GeneratedVPIStaticArrays, DirectIndexedNameInheritsProtectedArraySource) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  const size_t directory = get32(image.bytes, 12);
  const size_t objects = get64(image.bytes, 64);
  const size_t objectCount = get64(image.bytes, 72);
  uint32_t eventArray = UINT32_MAX;
  for (uint32_t index = 0; index != objectCount; ++index)
    if (get32(image.bytes, objects + size_t{index} * 96) >> 16 ==
        vpiNamedEventArray) {
      eventArray = index;
      break;
    }
  ASSERT_NE(eventArray, UINT32_MAX);
  const size_t properties = get64(image.bytes, directory + 112);
  const size_t propertyCount = get64(image.bytes, directory + 120);
  uint32_t packedArray = 0;
  ASSERT_TRUE(tryPackTableIndex(TableKind::Object, eventArray, packedArray));
  size_t insert = 0;
  for (; insert != propertyCount; ++insert) {
    FixedPropertyView row(image.bytes.data() + properties +
                          insert * FixedPropertyLayout.size);
    if (std::pair(row.getSourceIndexAndTable(), row.getSelector()) >
        std::pair(packedArray, uint16_t{vpiIsProtected}))
      break;
  }
  const size_t table = image.bytes.size();
  const size_t prefix = insert * FixedPropertyLayout.size;
  image.bytes.resize(table + (propertyCount + 1) * FixedPropertyLayout.size);
  std::copy_n(image.bytes.data() + properties, prefix,
              image.bytes.data() + table);
  std::copy_n(image.bytes.data() + properties + prefix,
              (propertyCount - insert) * FixedPropertyLayout.size,
              image.bytes.data() + table + prefix + FixedPropertyLayout.size);
  FixedPropertyWriter property(image.bytes.data() + table + prefix);
  property.setSourceIndexAndTable(packedArray);
  property.setSelector(vpiIsProtected);
  property.setPayload(1);
  put64(image.bytes, 24, image.bytes.size());
  put64(image.bytes, directory + 112, table);
  put64(image.bytes, directory + 120, propertyCount + 1);
  image.seal();
  talos_rt_execution_descriptor_v1 execution{
      TALOS_RT_VERSION,
      TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE | TALOS_RT_EXECUTION_VPI_READ,
      0,
      nullptr,
      0,
      image.bytes.data(),
      image.bytes.size(),
      image.execution.state_bit_count,
      0,
      nullptr,
      0,
      0,
      0,
      nullptr,
      0,
      nullptr,
      0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);

  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(context, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(context), TALOS_RT_OK);
  char arrayName[] = "top.events";
  char partialName[] = "top.events[0]";
  vpiHandle array = vpi_handle_by_name(arrayName, nullptr);
  ASSERT_NE(array, nullptr);
  EXPECT_EQ(vpi_get(vpiIsProtected, array), 1);
  EXPECT_EQ(vpi_handle_by_index(array, 0), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  vpiHandle partial = vpi_handle_by_name(partialName, nullptr);
  ASSERT_NE(partial, nullptr);
  EXPECT_EQ(vpi_get(vpiIsProtected, partial), 1);
  EXPECT_EQ(vpi_get_str(vpiName, partial), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_release_handle(partial), 1);
  EXPECT_EQ(vpi_release_handle(array), 1);
  talos_rt_v1_context_destroy(context);
}

TEST(GeneratedVPIStaticArrays, TraversesSparseAndEmptyGenerateArrays) {
  VPIContext fixture;
  fixture.start();

  char sparseName[] = "top.generated";
  vpiHandle sparse = vpi_handle_by_name(sparseName, nullptr);
  ASSERT_NE(sparse, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, sparse), 2);
  EXPECT_EQ(
      scanNames(vpi_iterate(vpiGenScope, sparse)),
      (std::vector<std::string>{"top.generated[-3]", "top.generated[5]"}));
  vpiHandle genScopes = vpi_iterate(vpiGenScope, sparse);
  ASSERT_NE(genScopes, nullptr);
  vpiHandle use = vpi_handle(vpiUse, genScopes);
  ASSERT_NE(use, nullptr);
  EXPECT_EQ(vpi_compare_objects(use, sparse), 1);
  EXPECT_EQ(vpi_release_handle(use), 1);
  EXPECT_EQ(
      scanNames(genScopes),
      (std::vector<std::string>{"top.generated[-3]", "top.generated[5]"}));
  for (PLI_INT32 index : {-3, 5}) {
    vpiHandle member = vpi_handle_by_index(sparse, index);
    ASSERT_NE(member, nullptr) << index;
    EXPECT_EQ(vpi_get(vpiType, member), vpiGenScope);
    EXPECT_EQ(vpi_get(vpiArrayMember, member), 1);
    // IEEE 1800-2023 37.85 gives a generated array member one reverse edge.
    vpiHandle container = vpi_handle(vpiGenScopeArray, member);
    ASSERT_NE(container, nullptr);
    EXPECT_EQ(vpi_compare_objects(container, sparse), 1);
    EXPECT_EQ(vpi_release_handle(container), 1);
    vpiHandle memberIndex = vpi_handle(vpiIndex, member);
    ASSERT_NE(memberIndex, nullptr);
    EXPECT_EQ(integerValue(memberIndex), index);
    EXPECT_EQ(vpi_release_handle(memberIndex), 1);
    char topName[] = "top";
    vpiHandle top = vpi_handle_by_name(topName, nullptr);
    ASSERT_NE(top, nullptr);
    vpiHandle instance = vpi_handle(vpiInstance, member);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(vpi_compare_objects(top, instance), 1);
    EXPECT_EQ(vpi_release_handle(instance), 1);
    EXPECT_EQ(vpi_release_handle(top), 1);
    EXPECT_EQ(vpi_release_handle(member), 1);
  }
  EXPECT_EQ(vpi_handle_by_index(sparse, 4), nullptr);

  char indexedName[] = "top.generated[-3]";
  vpiHandle namedMember = vpi_handle_by_name(indexedName, nullptr);
  ASSERT_NE(namedMember, nullptr);
  vpiHandle container = vpi_handle(vpiGenScopeArray, namedMember);
  ASSERT_NE(container, nullptr);
  EXPECT_EQ(vpi_compare_objects(container, sparse), 1);
  EXPECT_EQ(vpi_release_handle(container), 1);
  EXPECT_EQ(vpi_release_handle(namedMember), 1);
  EXPECT_EQ(vpi_release_handle(sparse), 1);

  char emptyName[] = "top.empty_generated";
  vpiHandle empty = vpi_handle_by_name(emptyName, nullptr);
  ASSERT_NE(empty, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, empty), 0);
  EXPECT_EQ(vpi_iterate(vpiGenScope, empty), nullptr);
  EXPECT_EQ(vpi_handle_by_index(empty, 0), nullptr);
  EXPECT_EQ(vpi_release_handle(empty), 1);

  char conditionalName[] = "top.conditional";
  vpiHandle conditional = vpi_handle_by_name(conditionalName, nullptr);
  ASSERT_NE(conditional, nullptr);
  EXPECT_EQ(vpi_handle(vpiGenScopeArray, conditional), nullptr);
  EXPECT_EQ(vpi_release_handle(conditional), 1);
}

TEST(GeneratedVPIStaticArrays, DiscoversGenerateArraysThroughTheirOwners) {
  VPIContext fixture;
  fixture.start();

  struct Query {
    const char *owner;
    const char *instance;
    const char *module;
    std::vector<std::string> arrays;
  };
  // IEEE 1800-2023 37.85 shows a separate vpiGenScopeArray iteration.
  const Query queries[] = {
      {"top", "top", "top", {"top.empty_generated", "top.generated"}},
      {"top.generated[-3]", "top", "top", {"top.generated[-3].nested"}},
      {"top.conditional", "top", "top", {"top.conditional.generated"}},
      {"top.i[2]", "top.i[2]", "top", {"top.i[2].generated"}},
      {"standalone", "standalone", nullptr, {"standalone.generated"}},
  };
  for (const auto &query : queries) {
    SCOPED_TRACE(query.owner);
    vpiHandle owner =
        vpi_handle_by_name(const_cast<char *>(query.owner), nullptr);
    ASSERT_NE(owner, nullptr);
    vpiHandle arrays = vpi_iterate(vpiGenScopeArray, owner);
    ASSERT_NE(arrays, nullptr);
    std::vector<std::string> names;
    while (vpiHandle array = vpi_scan(arrays)) {
      EXPECT_EQ(vpi_get(vpiType, array), vpiGenScopeArray);
      const char *name = vpi_get_str(vpiFullName, array);
      ASSERT_NE(name, nullptr);
      names.emplace_back(name);
      vpiHandle byName = vpi_handle_by_name(names.back().data(), nullptr);
      ASSERT_NE(byName, nullptr);
      EXPECT_EQ(vpi_compare_objects(byName, array), 1);
      vpiHandle instance = vpi_handle(vpiInstance, array);
      ASSERT_NE(instance, nullptr);
      EXPECT_STREQ(vpi_get_str(vpiFullName, instance), query.instance);
      vpiHandle module = vpi_handle(vpiModule, array);
      if (query.module) {
        ASSERT_NE(module, nullptr);
        EXPECT_STREQ(vpi_get_str(vpiFullName, module), query.module);
      } else {
        EXPECT_EQ(module, nullptr);
      }
    }
    std::sort(names.begin(), names.end());
    EXPECT_EQ(names, query.arrays);
  }
}

TEST(GeneratedVPIStaticArrays, NetOwnershipFollowsTheDeclaration) {
  VPIContext fixture;
  fixture.start();

  // IEEE 1800-2023 37.10 details 2 and 3, including a bit select written
  // in the enclosing module that names a net in the interface.
  char topName[] = "top";
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(top, nullptr);
  vpiHandle assignments = vpi_iterate(vpiContAssign, top);
  ASSERT_NE(assignments, nullptr);
  vpiHandle assignment = vpi_scan(assignments);
  ASSERT_NE(assignment, nullptr);
  vpiHandle sourceSelect = vpi_handle(vpiRhs, assignment);
  ASSERT_NE(sourceSelect, nullptr);
  EXPECT_EQ(vpi_get(vpiType, sourceSelect), vpiNetBit);
  EXPECT_EQ(vpi_scan(assignments), nullptr);

  char interfaceName[] = "top.i[2]";
  vpiHandle interface = vpi_handle_by_name(interfaceName, nullptr);
  ASSERT_NE(interface, nullptr);
  for (const char *name : {"top.i[2].bus", "top.i[2].bus[2]", "top.i[2].words",
                           "top.i[2].words[0]", "top.i[2].words[0][2]"}) {
    SCOPED_TRACE(name);
    vpiHandle net = vpi_handle_by_name(const_cast<char *>(name), nullptr);
    ASSERT_NE(net, nullptr);
    EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiInstance, net), interface), 1);
    EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiModule, net), top), 1);
  }
  EXPECT_EQ(
      vpi_compare_objects(vpi_handle(vpiInstance, sourceSelect), interface), 1);
  EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiModule, sourceSelect), top), 1);

  char standaloneName[] = "standalone";
  char netName[] = "standalone.net";
  vpiHandle standalone = vpi_handle_by_name(standaloneName, nullptr);
  vpiHandle net = vpi_handle_by_name(netName, nullptr);
  ASSERT_NE(standalone, nullptr);
  ASSERT_NE(net, nullptr);
  EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiInstance, net), standalone), 1);
  EXPECT_EQ(vpi_handle(vpiModule, net), nullptr);
}

TEST(GeneratedVPIStaticArrays, KeepsDeclaredNetsInTheirGenerateScope) {
  VPIContext fixture;
  fixture.start();

  char moduleName[] = "top";
  char scopeName[] = "top.generated[-3]";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  vpiHandle scope = vpi_handle_by_name(scopeName, nullptr);
  ASSERT_NE(module, nullptr);
  ASSERT_NE(scope, nullptr);

  vpiHandle nets = vpi_iterate(vpiNet, scope);
  ASSERT_NE(nets, nullptr);
  std::vector<std::string> names;
  while (vpiHandle net = vpi_scan(nets)) {
    const char *name = vpi_get_str(vpiFullName, net);
    ASSERT_NE(name, nullptr);
    names.emplace_back(name);
    EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiModule, net), module), 1);
    EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiInstance, net), module), 1);
  }
  std::sort(names.begin(), names.end());
  EXPECT_EQ(names, (std::vector<std::string>{"top.generated[-3].alias_net",
                                             "top.generated[-3].atomic",
                                             "top.generated[-3].link",
                                             "top.generated[-3].net"}));
  auto arrays = scanNames(vpi_iterate(vpiNetArray, scope));
  std::sort(arrays.begin(), arrays.end());
  EXPECT_EQ(arrays, (std::vector<std::string>{"top.generated[-3].bank",
                                              "top.generated[-3].nets"}));

  const auto moduleNets = scanNames(vpi_iterate(vpiNet, module));
  EXPECT_NE(std::find(moduleNets.begin(), moduleNets.end(), "top.implicit"),
            moduleNets.end());
  for (const auto &inventory :
       {moduleNets, scanNames(vpi_iterate(vpiNetArray, module))})
    for (const auto &name : inventory)
      EXPECT_NE(name.find("top.generated"), 0u);

  char aliasName[] = "top.generated[-3].alias_net";
  char physicalName[] = "top.implicit";
  vpiHandle alias = vpi_handle_by_name(aliasName, nullptr);
  vpiHandle physical = vpi_handle_by_name(physicalName, nullptr);
  ASSERT_NE(alias, nullptr);
  ASSERT_NE(physical, nullptr);
  EXPECT_EQ(vpi_compare_objects(alias, physical), 0);
  EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiSimNet, alias), physical), 1);
}

TEST(GeneratedVPIStaticArrays, ImplicitNetHasFirstReferenceFileAndZeroLine) {
  VPIContext fixture;
  fixture.start();

  char implicitName[] = "top.implicit";
  vpiHandle implicit = vpi_handle_by_name(implicitName, nullptr);
  ASSERT_NE(implicit, nullptr);
  EXPECT_EQ(vpi_get(vpiImplicitDecl, implicit), 1);
  EXPECT_EQ(vpi_get(vpiLineNo, implicit), 0);
  EXPECT_STREQ(vpi_get_str(vpiFile, implicit), "netref.sv");

  char explicitName[] = "top.i[2].bus";
  vpiHandle declared = vpi_handle_by_name(explicitName, nullptr);
  ASSERT_NE(declared, nullptr);
  EXPECT_EQ(vpi_get(vpiImplicitDecl, declared), 0);
  EXPECT_EQ(vpi_get(vpiLineNo, declared), 21);
  EXPECT_STREQ(vpi_get_str(vpiFile, declared), "netref.sv");
}

TEST(GeneratedVPIStaticArrays, IteratesUnpackedNetArrayLeaves) {
  VPIContext fixture;
  fixture.start();

  // IEEE 1800-2023 37.16 details 31 and 32. vpiNet spans all unpacked
  // dimensions. Each result is a whole net with the largest array parent.
  char gridName[] = "top.i[2].grid";
  vpiHandle grid = vpi_handle_by_name(gridName, nullptr);
  ASSERT_NE(grid, nullptr);
  EXPECT_EQ(vpi_get(vpiType, grid), vpiNetArray);
  EXPECT_EQ(vpi_iterate(vpiBit, grid), nullptr);
  vpiHandle leaves = vpi_iterate(vpiNet, grid);
  ASSERT_NE(leaves, nullptr);
  vpiHandle use = vpi_handle(vpiUse, leaves);
  ASSERT_NE(use, nullptr);
  EXPECT_EQ(vpi_compare_objects(use, grid), 1);
  std::vector<std::string> names;
  while (vpiHandle leaf = vpi_scan(leaves)) {
    EXPECT_EQ(vpi_get(vpiType, leaf), vpiNet);
    EXPECT_EQ(vpi_get(vpiSize, leaf), 4);
    EXPECT_EQ(vpi_get(vpiArrayMember, leaf), 1);
    const char *name = vpi_get_str(vpiFullName, leaf);
    ASSERT_NE(name, nullptr);
    names.emplace_back(name);
    vpiHandle indexed = vpi_handle_by_name(names.back().data(), nullptr);
    ASSERT_NE(indexed, nullptr);
    EXPECT_EQ(vpi_compare_objects(leaf, indexed), 1);
    vpiHandle parent = vpi_handle(vpiParent, leaf);
    ASSERT_NE(parent, nullptr);
    EXPECT_EQ(vpi_compare_objects(parent, grid), 1);
  }
  std::sort(names.begin(), names.end());
  EXPECT_EQ(names, (std::vector<std::string>{
                       "top.i[2].grid[-1][3]", "top.i[2].grid[-1][4]",
                       "top.i[2].grid[0][3]", "top.i[2].grid[0][4]"}));

  vpiHandle row = vpi_handle_by_index(grid, -1);
  ASSERT_NE(row, nullptr);
  vpiHandle rowLeaves = vpi_iterate(vpiNet, row);
  ASSERT_NE(rowLeaves, nullptr);
  auto rowNames = scanNames(rowLeaves);
  std::sort(rowNames.begin(), rowNames.end());
  EXPECT_EQ(rowNames, (std::vector<std::string>{"top.i[2].grid[-1][3]",
                                                "top.i[2].grid[-1][4]"}));
}

TEST(GeneratedVPIStaticArrays, KeepsArrayValuedNetsAtomic) {
  VPIContext fixture;
  fixture.start();

  // IEEE 1800-2023 6.6.7. A nettype whose value is an unpacked array still
  // denotes one net. Only the declaration's outer dimensions form an array
  // of separate nets.
  char singleName[] = "top.atomic_net";
  vpiHandle single = vpi_handle_by_name(singleName, nullptr);
  ASSERT_NE(single, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, single), 3);
  EXPECT_EQ(vpi_iterate(vpiNet, single), nullptr);

  char arrayName[] = "top.atomic_nets";
  vpiHandle array = vpi_handle_by_name(arrayName, nullptr);
  ASSERT_NE(array, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, array), 2);
  vpiHandle leaves = vpi_iterate(vpiNet, array);
  ASSERT_NE(leaves, nullptr);
  std::vector<std::string> names;
  while (vpiHandle leaf = vpi_scan(leaves)) {
    EXPECT_EQ(vpi_get(vpiType, leaf), vpiNetArray);
    EXPECT_EQ(vpi_get(vpiSize, leaf), 3);
    EXPECT_EQ(vpi_iterate(vpiNet, leaf), nullptr);
    const char *name = vpi_get_str(vpiFullName, leaf);
    ASSERT_NE(name, nullptr);
    names.emplace_back(name);
  }
  std::sort(names.begin(), names.end());
  EXPECT_EQ(names, (std::vector<std::string>{"top.atomic_nets[2]",
                                             "top.atomic_nets[3]"}));
}

TEST(GeneratedVPIStaticArrays, CountsNetsInAnArrayOfAtomicValues) {
  VPIContext fixture;
  fixture.start();

  char gridName[] = "top.atomic_grid";
  vpiHandle grid = vpi_handle_by_name(gridName, nullptr);
  ASSERT_NE(grid, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, grid), 4);
  vpiHandle row = vpi_handle_by_index(grid, -1);
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, row), 2);
  auto elements = scanNames(vpi_iterate(vpiNet, row));
  EXPECT_EQ(elements.size(), 2u);
}

TEST(GeneratedVPIStaticArrays, KeepsVariablesInTheirGenerateScope) {
  VPIContext fixture;
  fixture.start();

  char moduleName[] = "top";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  ASSERT_NE(module, nullptr);
  for (PLI_INT32 selector : {vpiVariables, vpiRegArray, vpiMemory})
    EXPECT_EQ(scanNames(vpi_iterate(selector, module)),
              (std::vector<std::string>{"top.words"}));
  EXPECT_EQ(vpi_iterate(vpiReg, module), nullptr);

  char memberName[] = "top.generated[-3]";
  vpiHandle member = vpi_handle_by_name(memberName, nullptr);
  ASSERT_NE(member, nullptr);
  auto names = scanNames(vpi_iterate(vpiVariables, member));
  std::sort(names.begin(), names.end());
  EXPECT_EQ(names, (std::vector<std::string>{"top.generated[-3].flags",
                                             "top.generated[-3].words"}));
  EXPECT_EQ(scanNames(vpi_iterate(vpiReg, member)),
            (std::vector<std::string>{"top.generated[-3].flags"}));
  for (PLI_INT32 selector : {vpiRegArray, vpiMemory})
    EXPECT_EQ(scanNames(vpi_iterate(selector, member)),
              (std::vector<std::string>{"top.generated[-3].words"}));

  char arrayName[] = "top.generated[-3].words";
  vpiHandle array = vpi_handle_by_name(arrayName, nullptr);
  ASSERT_NE(array, nullptr);
  vpiHandle selected = vpi_handle_by_index(array, 1);
  ASSERT_NE(selected, nullptr);
  for (vpiHandle variable : {array, selected}) {
    EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiScope, variable), member), 1);
    EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiModule, variable), module), 1);
    EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiInstance, variable), module),
              1);
  }

  char conditionalName[] = "top.conditional";
  char valueName[] = "top.conditional.value";
  vpiHandle conditional = vpi_handle_by_name(conditionalName, nullptr);
  vpiHandle value = vpi_handle_by_name(valueName, nullptr);
  ASSERT_NE(conditional, nullptr);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(scanNames(vpi_iterate(vpiVariables, conditional)),
            (std::vector<std::string>{valueName}));
  EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiScope, value), conditional), 1);
}

TEST(GeneratedVPIStaticArrays, DiscoversAssertionOccurrencesAcrossScopes) {
  VPIContext fixture;
  fixture.start();

  vpiHandle root = vpi_iterate(vpiAssertion, nullptr);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(vpi_handle(vpiUse, root), nullptr);
  std::vector<PLI_INT32> kinds;
  vpiHandle named = nullptr, unnamed = nullptr, immediate = nullptr;
  vpiHandle programAssertion = nullptr;
  while (vpiHandle assertion = vpi_scan(root)) {
    PLI_INT32 kind = vpi_get(vpiType, assertion);
    kinds.push_back(kind);
    if (kind == vpiAssert)
      named = assertion;
    if (kind == vpiCover)
      unnamed = assertion;
    if (kind == vpiImmediateAssert)
      immediate = assertion;
    if (kind == vpiAssume)
      programAssertion = assertion;
  }
  std::sort(kinds.begin(), kinds.end());
  EXPECT_EQ(kinds,
            (std::vector<PLI_INT32>{
                vpiPropertyInst, vpiPropertyInst, vpiImmediateAssert, vpiAssert,
                vpiAssume, vpiCover, vpiImmediateAssume, vpiImmediateCover}));
  ASSERT_NE(named, nullptr);
  ASSERT_NE(unnamed, nullptr);
  ASSERT_NE(immediate, nullptr);
  EXPECT_EQ(vpi_get(vpiIsClockInferred, named), 0);
  EXPECT_EQ(vpi_get(vpiIsClockInferred, unnamed), 1);
  EXPECT_EQ(vpi_get(vpiIsCoverSequence, unnamed), 1);
  EXPECT_EQ(vpi_get(vpiIsDeferred, immediate), 1);
  EXPECT_EQ(vpi_get(vpiIsFinal, immediate), 0);
  vpiHandle expression = vpi_handle(vpiExpr, immediate);
  ASSERT_NE(expression, nullptr);
  char flags[] = "top.generated[-3].flags";
  EXPECT_EQ(vpi_compare_objects(expression, vpi_handle_by_name(flags, nullptr)),
            1);
  EXPECT_EQ(integerValue(expression), 0);
  EXPECT_STREQ(vpi_get_str(vpiName, named), "check");
  EXPECT_EQ(vpi_get_str(vpiName, unnamed), nullptr);
  char label[] = "top.check";
  EXPECT_EQ(vpi_compare_objects(named, vpi_handle_by_name(label, nullptr)), 1);
  const struct {
    vpiHandle assertion;
    PLI_INT32 line, column, endLine, endColumn;
  } ranges[] = {{named, 20, 3, 22, 19},
                {unnamed, 30, 4, 30, 31},
                {immediate, 41, 5, 41, 27}};
  for (const auto &range : ranges) {
    EXPECT_STREQ(vpi_get_str(vpiFile, range.assertion), "assertions.sv");
    EXPECT_EQ(vpi_get(vpiStartLine, range.assertion), range.line);
    EXPECT_EQ(vpi_get(vpiColumn, range.assertion), range.column);
    EXPECT_EQ(vpi_get(vpiEndLine, range.assertion), range.endLine);
    EXPECT_EQ(vpi_get(vpiEndColumn, range.assertion), range.endColumn);
  }
  char absentLabel[] = "standalone.check";
  vpiHandle absent = vpi_handle_by_name(absentLabel, nullptr);
  ASSERT_NE(absent, nullptr);
  for (PLI_INT32 property : {vpiStartLine, vpiColumn, vpiEndLine, vpiEndColumn})
    EXPECT_EQ(vpi_get(property, absent), vpiUndefined);

  char scopeName[] = "top.conditional";
  vpiHandle scope = vpi_handle_by_name(scopeName, nullptr);
  ASSERT_NE(scope, nullptr);
  vpiHandle local = vpi_iterate(vpiAssertion, scope);
  ASSERT_NE(local, nullptr);
  unsigned covers = 0, propertyCalls = 0;
  while (vpiHandle item = vpi_scan(local)) {
    covers += vpi_compare_objects(item, unnamed);
    propertyCalls += vpi_get(vpiType, item) == vpiPropertyInst;
    EXPECT_EQ(vpi_release_handle(item), 1);
  }
  EXPECT_EQ(covers, 1u);
  EXPECT_EQ(propertyCalls, 1u);

  char moduleName[] = "top";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  ASSERT_NE(module, nullptr);
  for (vpiHandle assertion : {named, unnamed, immediate}) {
    vpiHandle instance = vpi_handle(vpiInstance, assertion);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(vpi_compare_objects(instance, module), 1);
    EXPECT_EQ(vpi_release_handle(instance), 1);
  }
  ASSERT_NE(programAssertion, nullptr);
  char programName[] = "standalone";
  vpiHandle program = vpi_handle_by_name(programName, nullptr);
  vpiHandle programInstance = vpi_handle(vpiInstance, programAssertion);
  ASSERT_NE(program, nullptr);
  ASSERT_NE(programInstance, nullptr);
  EXPECT_EQ(vpi_compare_objects(programInstance, program), 1);
  EXPECT_EQ(vpi_release_handle(programInstance), 1);
  EXPECT_EQ(vpi_release_handle(program), 1);

  vpiHandle inventory = vpi_iterate(vpiAssertion, module);
  ASSERT_NE(inventory, nullptr);
  std::array<unsigned, 3> matches{};
  while (vpiHandle assertion = vpi_scan(inventory)) {
    matches[0] += vpi_compare_objects(assertion, named);
    matches[1] += vpi_compare_objects(assertion, unnamed);
    matches[2] += vpi_compare_objects(assertion, immediate);
    EXPECT_NE(vpi_get(vpiType, assertion), vpiAssume);
  }
  EXPECT_EQ(matches, (std::array<unsigned, 3>{1, 1, 1}));
}

TEST(GeneratedVPIStaticArrays, TraversesAssertionPropertiesAndDisables) {
  VPIContext fixture;
  fixture.start();

  char assertionName[] = "top.check";
  char declarationName[] = "top.prop_decl";
  char generateName[] = "top.conditional";
  char signalName[] = "top.generated[-3].flags";
  char topName[] = "top";
  vpiHandle assertion = vpi_handle_by_name(assertionName, nullptr);
  vpiHandle declaration = vpi_handle_by_name(declarationName, nullptr);
  vpiHandle generate = vpi_handle_by_name(generateName, nullptr);
  vpiHandle signal = vpi_handle_by_name(signalName, nullptr);
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(assertion, nullptr);
  ASSERT_NE(declaration, nullptr);
  ASSERT_NE(generate, nullptr);
  ASSERT_NE(signal, nullptr);
  ASSERT_NE(top, nullptr);
  vpiHandle spec = vpi_handle(vpiProperty, assertion);
  ASSERT_NE(spec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, spec), vpiPropertySpec);
  vpiHandle disable = vpi_handle(vpiDisableCondition, spec);
  ASSERT_NE(disable, nullptr);
  EXPECT_EQ(vpi_compare_objects(disable, signal), 1);
  EXPECT_EQ(vpi_handle(vpiDisableCondition, assertion), nullptr);
  vpiHandle nested = vpi_handle(vpiPropertyExpr, spec);
  ASSERT_NE(nested, nullptr);
  EXPECT_EQ(vpi_get(vpiType, nested), vpiPropertyInst);

  vpiHandle inventory = vpi_iterate(vpiAssertion, generate);
  ASSERT_NE(inventory, nullptr);
  vpiHandle cover = nullptr, scopedCall = nullptr;
  while (vpiHandle item = vpi_scan(inventory)) {
    if (vpi_get(vpiType, item) == vpiCover)
      cover = item;
    else if (vpi_get(vpiType, item) == vpiPropertyInst)
      scopedCall = item;
    else
      ADD_FAILURE() << "unexpected generated assertion kind";
  }
  ASSERT_NE(cover, nullptr);
  ASSERT_NE(scopedCall, nullptr);
  vpiHandle instance = vpi_handle(vpiProperty, cover);
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(vpi_get(vpiType, instance), vpiPropertyInst);
  EXPECT_EQ(vpi_compare_objects(instance, nested), 0);
  EXPECT_EQ(vpi_compare_objects(instance, scopedCall), 1);
  vpiHandle zero = vpi_handle(vpiDisableCondition, instance);
  ASSERT_NE(zero, nullptr);
  EXPECT_EQ(vpi_get(vpiType, zero), vpiConstant);
  EXPECT_EQ(integerValue(zero), 0);

  vpiHandle definitionSpec = vpi_handle(vpiPropertySpec, declaration);
  ASSERT_NE(definitionSpec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, definitionSpec), vpiPropertySpec);
  EXPECT_EQ(vpi_compare_objects(definitionSpec, spec), 0);
  EXPECT_EQ(vpi_handle(vpiDisableCondition, definitionSpec), nullptr);
  vpiHandle definitionExpr = vpi_handle(vpiPropertyExpr, definitionSpec);
  ASSERT_NE(definitionExpr, nullptr);
  EXPECT_EQ(vpi_compare_objects(definitionExpr, signal), 1);
  for (vpiHandle call : {instance, nested}) {
    vpiHandle sharedDeclaration = vpi_handle(vpiPropertyDecl, call);
    vpiHandle enclosingInstance = vpi_handle(vpiInstance, call);
    ASSERT_NE(sharedDeclaration, nullptr);
    ASSERT_NE(enclosingInstance, nullptr);
    EXPECT_EQ(vpi_compare_objects(sharedDeclaration, declaration), 1);
    EXPECT_EQ(vpi_compare_objects(enclosingInstance, top), 1);
    EXPECT_EQ(vpi_release_handle(sharedDeclaration), 1);
    EXPECT_EQ(vpi_release_handle(enclosingInstance), 1);
  }
  for (vpiHandle handle :
       {assertion, declaration, generate, signal, top, spec, disable, nested,
        cover, scopedCall, instance, zero, definitionSpec, definitionExpr})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, ReadsTemporalOperandsAndStrength) {
  VPIContext fixture;
  fixture.start();
  char name[] = "standalone.check";
  vpiHandle assertion = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(assertion, nullptr);
  vpiHandle specification = vpi_handle(vpiProperty, assertion);
  ASSERT_NE(specification, nullptr);
  vpiHandle temporal = vpi_handle(vpiPropertyExpr, specification);
  ASSERT_NE(temporal, nullptr);
  EXPECT_EQ(vpi_get(vpiType, temporal), vpiOperation);
  EXPECT_EQ(vpi_get(vpiOpType, temporal), vpiEventuallyOp);
  EXPECT_EQ(vpi_get(vpiOpStrong, temporal), 1);

  vpiHandle arguments = vpi_iterate(vpiOperand, temporal);
  ASSERT_NE(arguments, nullptr);
  vpiHandle property = vpi_scan(arguments);
  vpiHandle lower = vpi_scan(arguments);
  vpiHandle upper = vpi_scan(arguments);
  ASSERT_NE(property, nullptr);
  ASSERT_NE(lower, nullptr);
  ASSERT_NE(upper, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, property), vpiOverlapImplyOp);
  EXPECT_EQ(vpi_get(vpiOpStrong, property), vpiUndefined);
  EXPECT_EQ(integerValue(lower), 2);
  EXPECT_EQ(vpi_get(vpiType, upper), vpiConstant);
  EXPECT_EQ(vpi_get(vpiConstType, upper), vpiUnboundedConst);
  EXPECT_STREQ(vpi_get_str(vpiDecompile, upper), "$");
  EXPECT_EQ(vpi_scan(arguments), nullptr);
  const char *spelling = vpi_get_str(vpiDecompile, temporal);
  ASSERT_NE(spelling, nullptr);
  EXPECT_NE(std::string_view(spelling).find("s_eventually["),
            std::string_view::npos);
  EXPECT_NE(std::string_view(spelling).find(" : $]"), std::string_view::npos);
  for (vpiHandle handle :
       {assertion, specification, temporal, property, lower, upper})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsCorruptTemporalEncoding) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  uint8_t *eventually = nullptr;
  uint8_t *unbounded = nullptr;
  for (uint64_t index = 0; index != directory.getExpressionNodeCount();
       ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getExpressionNodeOffset() +
                     index * ExpressionNodeLayout.size;
    ExpressionNodeView node(bytes);
    if (node.getKind() == vpiOperation && node.getCode() == vpiEventuallyOp)
      eventually = bytes;
    else if (node.getKind() == vpiConstant &&
             node.getCode() == vpiUnboundedConst)
      unbounded = bytes;
  }
  ASSERT_NE(eventually, nullptr);
  ASSERT_NE(unbounded, nullptr);
  EXPECT_EQ(ExpressionNodeView(eventually).getFrozenValueIndex(),
            expressionTemporal | expressionStrengthKnown | expressionStrong);
  ExpressionNodeWriter(eventually)
      .setFrozenValueIndex(expressionTemporal | expressionStrong);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
  ExpressionNodeWriter(eventually)
      .setFrozenValueIndex(expressionTemporal | expressionStrengthKnown);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
  ExpressionNodeWriter(eventually)
      .setFrozenValueIndex(expressionTemporal | expressionStrengthKnown |
                           expressionStrong);
  ExpressionNodeWriter(unbounded).setFrozenValueIndex(0);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, ReadsCaseItemsAndNestedPropertyClock) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.other_prop";
  char signalName[] = "top.generated[-3].flags";
  vpiHandle declaration = vpi_handle_by_name(name, nullptr);
  vpiHandle signal = vpi_handle_by_name(signalName, nullptr);
  ASSERT_NE(declaration, nullptr);
  ASSERT_NE(signal, nullptr);
  vpiHandle spec = vpi_handle(vpiPropertySpec, declaration);
  ASSERT_NE(spec, nullptr);
  EXPECT_EQ(vpi_handle(vpiClockingEvent, spec), nullptr);
  vpiHandle property = vpi_handle(vpiPropertyExpr, spec);
  ASSERT_NE(property, nullptr);
  EXPECT_EQ(vpi_get(vpiType, property), vpiCaseProperty);
  EXPECT_EQ(vpi_iterate(vpiOperand, property), nullptr);
  EXPECT_EQ(vpi_handle(vpiCasePropertyItem, property), nullptr);
  vpiHandle condition = vpi_handle(vpiCondition, property);
  ASSERT_NE(condition, nullptr);
  EXPECT_EQ(vpi_compare_objects(condition, signal), 1);

  vpiHandle items = vpi_iterate(vpiCasePropertyItem, property);
  ASSERT_NE(items, nullptr);
  vpiHandle labeled = vpi_scan(items);
  vpiHandle fallback = vpi_scan(items);
  ASSERT_NE(labeled, nullptr);
  ASSERT_NE(fallback, nullptr);
  EXPECT_EQ(vpi_scan(items), nullptr);
  EXPECT_EQ(vpi_get(vpiType, labeled), vpiCasePropertyItem);
  EXPECT_EQ(vpi_get(vpiType, fallback), vpiCasePropertyItem);
  EXPECT_EQ(vpi_compare_objects(labeled, fallback), 0);
  EXPECT_EQ(vpi_iterate(vpiExpr, fallback), nullptr);
  EXPECT_EQ(vpi_handle(vpiExpr, labeled), nullptr);
  vpiHandle labels = vpi_iterate(vpiExpr, labeled);
  ASSERT_NE(labels, nullptr);
  for (unsigned index = 0; index != 2; ++index) {
    vpiHandle label = vpi_scan(labels);
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(vpi_compare_objects(label, signal), 1);
    EXPECT_EQ(vpi_release_handle(label), 1);
  }
  EXPECT_EQ(vpi_scan(labels), nullptr);

  vpiHandle clocked = vpi_handle(vpiPropertyExpr, labeled);
  vpiHandle defaultBody = vpi_handle(vpiPropertyExpr, fallback);
  ASSERT_NE(clocked, nullptr);
  ASSERT_NE(defaultBody, nullptr);
  EXPECT_EQ(vpi_get(vpiType, clocked), vpiClockedProp);
  EXPECT_EQ(vpi_compare_objects(defaultBody, signal), 1);
  vpiHandle event = vpi_handle(vpiClockingEvent, clocked);
  vpiHandle body = vpi_handle(vpiPropertyExpr, clocked);
  ASSERT_NE(event, nullptr);
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, event), vpiIffOp);
  vpiHandle operands = vpi_iterate(vpiOperand, event);
  ASSERT_NE(operands, nullptr);
  vpiHandle edge = vpi_scan(operands);
  vpiHandle enable = vpi_scan(operands);
  ASSERT_NE(edge, nullptr);
  ASSERT_NE(enable, nullptr);
  EXPECT_EQ(vpi_scan(operands), nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, edge), vpiPosedgeOp);
  EXPECT_EQ(vpi_compare_objects(enable, signal), 1);
  EXPECT_EQ(vpi_compare_objects(body, signal), 1);
  for (vpiHandle handle :
       {declaration, signal, spec, property, condition, labeled, fallback,
        clocked, defaultBody, event, body, edge, enable})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsTemporalOperatorInPropertyClockSlot) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getExpressionNodeCount();
       ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getExpressionNodeOffset() +
                     index * ExpressionNodeLayout.size;
    ExpressionNodeView clocked(bytes);
    if (clocked.getKind() != vpiClockedProp)
      continue;
    // The first operand is the event, owned by the same compact template.
    for (uint64_t recipeIndex = 0;
         recipeIndex != directory.getExpressionTemplateCount(); ++recipeIndex) {
      ExpressionTemplateView recipe(
          image.bytes.data() + directory.getExpressionTemplateOffset() +
          recipeIndex * ExpressionTemplateLayout.size);
      if (index < recipe.getFirstNode() ||
          index - recipe.getFirstNode() >= recipe.getNodeCount())
        continue;
      auto firstChild = [&](ExpressionNodeView node) -> uint8_t * {
        ExpressionOperandView operand(
            image.bytes.data() + directory.getExpressionOperandOffset() +
            (recipe.getFirstOperand() + node.getFirstOperand()) *
                ExpressionOperandLayout.size);
        if (operand.getTarget() >= recipe.getNodeCount())
          return nullptr;
        return image.bytes.data() + directory.getExpressionNodeOffset() +
               (recipe.getFirstNode() + operand.getTarget()) *
                   ExpressionNodeLayout.size;
      };
      uint8_t *event = firstChild(clocked);
      ASSERT_NE(event, nullptr);
      ASSERT_EQ(ExpressionNodeView(event).getCode(), vpiIffOp);
      ExpressionNodeWriter(event).setFrozenValueIndex(expressionTemporal);
      image.seal();
      EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
                TALOS_RT_INVALID_DESIGN);
      ExpressionNodeWriter(event).setFrozenValueIndex(UINT32_MAX);
      uint8_t *edge = firstChild(ExpressionNodeView(event));
      ASSERT_NE(edge, nullptr);
      ASSERT_EQ(ExpressionNodeView(edge).getCode(), vpiPosedgeOp);
      // A unary property operator is valid in the same layout, with the
      // same child, but cannot represent an event.
      ExpressionNodeWriter(edge).setCode(vpiNotOp);
      ExpressionNodeWriter(edge).setFrozenValueIndex(expressionTemporal);
      image.seal();
      EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
                TALOS_RT_INVALID_DESIGN);
      return;
    }
  }
  FAIL() << "missing clocked property fixture";
}

TEST(GeneratedVPIStaticArrays, ReadsPropertyFormalsInDeclarationOrder) {
  VPIContext fixture;
  fixture.start();

  char name[] = "top.prop_decl";
  vpiHandle declaration = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(declaration, nullptr);
  vpiHandle formals = vpi_iterate(vpiPropFormalDecl, declaration);
  ASSERT_NE(formals, nullptr);
  constexpr std::array<const char *, 3> expected{"first", "second", "local"};
  for (size_t index = 0; index != expected.size(); ++index) {
    vpiHandle formal = vpi_scan(formals);
    ASSERT_NE(formal, nullptr);
    EXPECT_EQ(vpi_get(vpiType, formal), vpiPropFormalDecl);
    EXPECT_STREQ(vpi_get_str(vpiName, formal), expected[index]);
    EXPECT_EQ(vpi_get(vpiDirection, formal),
              index == 2 ? vpiInput : vpiNoDirection);
    vpiHandle type = vpi_handle(vpiTypespec, formal);
    if (index == 0) {
      EXPECT_EQ(type, nullptr);
    } else {
      ASSERT_NE(type, nullptr);
      EXPECT_EQ(vpi_get(vpiType, type), vpiIntTypespec);
      EXPECT_EQ(vpi_release_handle(type), 1);
    }
    vpiHandle value = vpi_handle(vpiExpr, formal);
    if (index == 1) {
      ASSERT_NE(value, nullptr);
      EXPECT_EQ(vpi_get(vpiType, value), vpiConstant);
      EXPECT_EQ(integerValue(value), 3);
      EXPECT_EQ(vpi_release_handle(value), 1);
    } else {
      EXPECT_EQ(value, nullptr);
    }
    EXPECT_EQ(vpi_release_handle(formal), 1);
  }
  EXPECT_EQ(vpi_scan(formals), nullptr);
  char formalPath[] = "top.prop_decl.second";
  EXPECT_EQ(vpi_handle_by_name(formalPath, nullptr), nullptr);
  EXPECT_EQ(vpi_release_handle(declaration), 1);
}

TEST(GeneratedVPIStaticArrays, ReadsAssertionLocalDeclarationsWithoutValues) {
  VPIContext fixture;
  fixture.start();
  char topName[] = "top";
  char propertyName[] = "top.prop_decl";
  char sequenceName[] = "top.ordered_seq";
  char localPath[] = "top.ordered_seq.scratch.slot";
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  vpiHandle property = vpi_handle_by_name(propertyName, nullptr);
  vpiHandle sequence = vpi_handle_by_name(sequenceName, nullptr);
  ASSERT_NE(top, nullptr);
  ASSERT_NE(property, nullptr);
  ASSERT_NE(sequence, nullptr);
  EXPECT_EQ(vpi_get(vpiType, top), vpiModule);
  EXPECT_EQ(vpi_handle_by_name(localPath, nullptr), nullptr);

  for (vpiHandle declaration : {property, sequence}) {
    vpiHandle variables = vpi_iterate(vpiVariables, declaration);
    ASSERT_NE(variables, nullptr);
    vpiHandle local = vpi_scan(variables);
    ASSERT_NE(local, nullptr);
    EXPECT_EQ(vpi_get(vpiType, local), vpiIntVar);
    EXPECT_STREQ(vpi_get_str(vpiName, local),
                 declaration == property ? "top" : "scratch.slot");
    EXPECT_EQ(vpi_get_str(vpiFullName, local), nullptr);
    EXPECT_EQ(vpi_get(vpiSize, local), 32);
    EXPECT_EQ(vpi_get(vpiSigned, local), 1);
    EXPECT_EQ(vpi_get(vpiScalar, local), 0);
    EXPECT_EQ(vpi_get(vpiVector, local), 1);
    EXPECT_EQ(vpi_get(vpiAutomatic, local), 1);
    vpiHandle type = vpi_handle(vpiTypespec, local);
    ASSERT_NE(type, nullptr);
    EXPECT_EQ(vpi_get(vpiType, type), vpiIntTypespec);
    EXPECT_EQ(vpi_release_handle(type), 1);
    s_vpi_value value{};
    value.format = vpiIntVal;
    value.value.integer = 27;
    vpi_get_value(local, &value);
    EXPECT_EQ(value.format, vpiIntVal);
    EXPECT_EQ(value.value.integer, 27);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    EXPECT_EQ(vpi_put_value(local, &value, nullptr, vpiNoDelay), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    EXPECT_EQ(vpi_release_handle(local), 1);

    if (declaration == sequence) {
      vpiHandle array = vpi_scan(variables);
      ASSERT_NE(array, nullptr);
      EXPECT_EQ(vpi_get(vpiType, array), vpiRegArray);
      EXPECT_STREQ(vpi_get_str(vpiName, array), "words");
      EXPECT_EQ(vpi_get(vpiSize, array), 2);
      EXPECT_EQ(vpi_get(vpiArrayType, array), vpiStaticArray);
      EXPECT_EQ(vpi_get(vpiIsMemory, array), 1);
      vpiHandle arrayType = vpi_handle(vpiTypespec, array);
      ASSERT_NE(arrayType, nullptr);
      EXPECT_EQ(vpi_get(vpiType, arrayType), vpiArrayTypespec);
      EXPECT_EQ(vpi_handle_by_index(array, 0), nullptr);
      EXPECT_EQ(vpi_release_handle(arrayType), 1);
      EXPECT_EQ(vpi_release_handle(array), 1);
    }
    EXPECT_EQ(vpi_scan(variables), nullptr);
  }
  for (vpiHandle handle : {top, property, sequence})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsAssertionLocalWithMismatchedType) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getStaticObjectCount(); ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getStaticObjectOffset() +
                     index * StaticObjectLayout.size;
    StaticObjectView variable(bytes);
    if (!(variable.getFlags() & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL) ||
        variable.getVPIKind() != vpiIntVar)
      continue;
    StaticObjectWriter(bytes).setVPIKind(vpiRealVar);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing assertion local fixture";
}

TEST(GeneratedVPIStaticArrays, ReadsOrderedSequenceFormalsAndDefaults) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.ordered_seq";
  vpiHandle declaration = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(declaration, nullptr);
  EXPECT_EQ(vpi_get(vpiType, declaration), vpiSequenceDecl);
  vpiHandle formals = vpi_iterate(vpiSeqFormalDecl, declaration);
  ASSERT_NE(formals, nullptr);
  constexpr std::array<const char *, 5> names{"first", "second", "input_local",
                                              "output_local", "inout_local"};
  constexpr std::array<PLI_INT32, 5> directions{vpiNoDirection, vpiNoDirection,
                                                vpiInput, vpiOutput, vpiInout};
  for (size_t index = 0; index != names.size(); ++index) {
    vpiHandle formal = vpi_scan(formals);
    ASSERT_NE(formal, nullptr);
    EXPECT_EQ(vpi_get(vpiType, formal), vpiSeqFormalDecl);
    EXPECT_STREQ(vpi_get_str(vpiName, formal), names[index]);
    EXPECT_EQ(vpi_get(vpiDirection, formal), directions[index]);
    vpiHandle type = vpi_handle(vpiTypespec, formal);
    if (index == 0) {
      EXPECT_EQ(type, nullptr);
    } else {
      ASSERT_NE(type, nullptr);
      EXPECT_EQ(vpi_get(vpiType, type), vpiIntTypespec);
      EXPECT_EQ(vpi_release_handle(type), 1);
    }
    vpiHandle value = vpi_handle(vpiExpr, formal);
    if (index == 1) {
      ASSERT_NE(value, nullptr);
      EXPECT_EQ(vpi_get(vpiType, value), vpiConstant);
      EXPECT_EQ(integerValue(value), 2);
      EXPECT_EQ(vpi_release_handle(value), 1);
    } else {
      EXPECT_EQ(value, nullptr);
    }
    EXPECT_EQ(vpi_release_handle(formal), 1);
  }
  EXPECT_EQ(vpi_scan(formals), nullptr);
  char localPath[] = "top.ordered_seq.second";
  EXPECT_EQ(vpi_handle_by_name(localPath, nullptr), nullptr);
  EXPECT_EQ(vpi_release_handle(declaration), 1);
}

TEST(GeneratedVPIStaticArrays, ReadsTheLexicalBodyOfASequenceWithoutFormals) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.plain_seq";
  char signalName[] = "top.generated[-3].flags";
  vpiHandle declaration = vpi_handle_by_name(name, nullptr);
  vpiHandle signal = vpi_handle_by_name(signalName, nullptr);
  ASSERT_NE(declaration, nullptr);
  ASSERT_NE(signal, nullptr);
  EXPECT_EQ(vpi_iterate(vpiSeqFormalDecl, declaration), nullptr);
  vpiHandle body = vpi_handle(vpiExpr, declaration);
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, body), vpiCycleDelayOp);
  vpiHandle operands = vpi_iterate(vpiOperand, body);
  ASSERT_NE(operands, nullptr);
  vpiHandle lhs = vpi_scan(operands);
  vpiHandle rhs = vpi_scan(operands);
  vpiHandle delay = vpi_scan(operands);
  ASSERT_NE(lhs, nullptr);
  ASSERT_NE(rhs, nullptr);
  ASSERT_NE(delay, nullptr);
  EXPECT_EQ(vpi_compare_objects(lhs, signal), 1);
  EXPECT_EQ(vpi_compare_objects(rhs, signal), 1);
  EXPECT_EQ(integerValue(delay), 1);
  EXPECT_EQ(vpi_scan(operands), nullptr);
  for (vpiHandle handle : {declaration, signal, body, lhs, rhs, delay})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, ReadsNestedSequenceCallsAndTheirExactArguments) {
  VPIContext fixture;
  fixture.start();
  char callerName[] = "standalone.calls";
  char scopeName[] = "standalone";
  char calleeName[] = "top.callee";
  char plainName[] = "top.plain_seq";
  char eventName[] = "top.event";
  char signalName[] = "top.generated[-3].flags";
  vpiHandle caller = vpi_handle_by_name(callerName, nullptr);
  vpiHandle scope = vpi_handle_by_name(scopeName, nullptr);
  vpiHandle callee = vpi_handle_by_name(calleeName, nullptr);
  vpiHandle plain = vpi_handle_by_name(plainName, nullptr);
  vpiHandle event = vpi_handle_by_name(eventName, nullptr);
  vpiHandle signal = vpi_handle_by_name(signalName, nullptr);
  ASSERT_NE(caller, nullptr);
  ASSERT_NE(scope, nullptr);
  ASSERT_NE(callee, nullptr);
  ASSERT_NE(plain, nullptr);
  ASSERT_NE(event, nullptr);
  ASSERT_NE(signal, nullptr);
  vpiHandle intersection = vpi_handle(vpiExpr, caller);
  ASSERT_NE(intersection, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, intersection), vpiIntersectOp);
  vpiHandle operands = vpi_iterate(vpiOperand, intersection);
  ASSERT_NE(operands, nullptr);
  vpiHandle call = vpi_scan(operands);
  vpiHandle empty = vpi_scan(operands);
  ASSERT_NE(call, nullptr);
  ASSERT_NE(empty, nullptr);
  EXPECT_EQ(vpi_scan(operands), nullptr);
  EXPECT_EQ(vpi_get(vpiType, call), vpiSequenceInst);
  EXPECT_EQ(vpi_get(vpiType, empty), vpiSequenceInst);
  EXPECT_EQ(vpi_get(vpiOpStrong, call), vpiUndefined);
  EXPECT_EQ(vpi_compare_objects(call, empty), 0);
  EXPECT_EQ(vpi_iterate(vpiOperand, call), nullptr);
  EXPECT_EQ(vpi_iterate(vpiArgument, empty), nullptr);
  vpiHandle target = vpi_handle(vpiSequenceDecl, call);
  vpiHandle emptyTarget = vpi_handle(vpiSequenceDecl, empty);
  vpiHandle instance = vpi_handle(vpiInstance, call);
  ASSERT_NE(target, nullptr);
  ASSERT_NE(emptyTarget, nullptr);
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(vpi_compare_objects(target, callee), 1);
  EXPECT_EQ(vpi_compare_objects(emptyTarget, plain), 1);
  EXPECT_EQ(vpi_compare_objects(instance, scope), 1);
  vpiHandle arguments = vpi_iterate(vpiArgument, call);
  ASSERT_NE(arguments, nullptr);
  for (vpiHandle expected : {event, event, signal, signal}) {
    vpiHandle argument = vpi_scan(arguments);
    ASSERT_NE(argument, nullptr);
    EXPECT_EQ(vpi_compare_objects(argument, expected), 1);
    EXPECT_EQ(vpi_release_handle(argument), 1);
  }
  EXPECT_EQ(vpi_scan(arguments), nullptr);
  for (vpiHandle handle :
       {caller, scope, callee, plain, event, signal, intersection, call, empty,
        target, emptyTarget, instance})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsSequenceCallWithWrongFormalCount) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getExpressionRootBindingCount();
       ++index) {
    ExpressionRootBindingView root(image.bytes.data() +
                                   directory.getExpressionRootBindingOffset() +
                                   index * ExpressionRootBindingLayout.size);
    if (root.getTemplateIndex() >= directory.getExpressionTemplateCount())
      continue;
    ExpressionTemplateView recipe(
        image.bytes.data() + directory.getExpressionTemplateOffset() +
        root.getTemplateIndex() * ExpressionTemplateLayout.size);
    uint8_t *emptyDeclaration = nullptr, *argumentDeclaration = nullptr;
    for (uint32_t ordinal = 0; ordinal != recipe.getNodeCount(); ++ordinal) {
      ExpressionNodeView node(
          image.bytes.data() + directory.getExpressionNodeOffset() +
          (recipe.getFirstNode() + ordinal) * ExpressionNodeLayout.size);
      if (node.getKind() != vpiSequenceInst)
        continue;
      ExpressionOperandView operand(
          image.bytes.data() + directory.getExpressionOperandOffset() +
          (recipe.getFirstOperand() + node.getFirstOperand()) *
              ExpressionOperandLayout.size);
      constexpr uint32_t leafFlag = UINT32_C(1) << 31;
      ASSERT_NE(operand.getTarget() & leafFlag, 0u);
      uint32_t leaf = operand.getTarget() & ~leafFlag;
      ASSERT_LT(leaf, recipe.getLeafCount());
      uint8_t *target =
          image.bytes.data() + directory.getExpressionLeafOffset() +
          (root.getFirstLeaf() + leaf) * ExpressionLeafLayout.size;
      if (node.getOperandCount() == 1)
        emptyDeclaration = target;
      else
        argumentDeclaration = target;
    }
    if (!emptyDeclaration || !argumentDeclaration)
      continue;
    // Both targets are valid SequenceDecls, but only one has four formals.
    ExpressionLeafWriter(argumentDeclaration)
        .setTarget(ExpressionLeafView(emptyDeclaration).getTarget());
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing nested sequence call fixture";
}

TEST(GeneratedVPIStaticArrays, ReadsMulticlockSequencesAndLocalDelayRanges) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.multi_decl";
  char signalName[] = "top.generated[-3].flags";
  vpiHandle declaration = vpi_handle_by_name(name, nullptr);
  vpiHandle signal = vpi_handle_by_name(signalName, nullptr);
  ASSERT_NE(declaration, nullptr);
  ASSERT_NE(signal, nullptr);
  vpiHandle spec = vpi_handle(vpiPropertySpec, declaration);
  ASSERT_NE(spec, nullptr);
  vpiHandle negation = vpi_handle(vpiPropertyExpr, spec);
  ASSERT_NE(negation, nullptr);
  vpiHandle operands = vpi_iterate(vpiOperand, negation);
  ASSERT_NE(operands, nullptr);
  vpiHandle multiclock = vpi_scan(operands);
  ASSERT_NE(multiclock, nullptr);
  EXPECT_EQ(vpi_scan(operands), nullptr);
  EXPECT_EQ(vpi_get(vpiType, multiclock), vpiMulticlockSequenceExpr);
  EXPECT_EQ(vpi_get(vpiOpStrong, multiclock), 1);
  EXPECT_EQ(vpi_iterate(vpiOperand, multiclock), nullptr);
  EXPECT_EQ(vpi_handle(vpiClockedSeq, multiclock), nullptr);

  vpiHandle segments = vpi_iterate(vpiClockedSeq, multiclock);
  ASSERT_NE(segments, nullptr);
  vpiHandle first = vpi_scan(segments);
  vpiHandle second = vpi_scan(segments);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(vpi_scan(segments), nullptr);
  EXPECT_EQ(vpi_get(vpiType, first), vpiClockedSeq);
  EXPECT_EQ(vpi_get(vpiType, second), vpiClockedSeq);
  EXPECT_EQ(vpi_compare_objects(first, second), 0);
  vpiHandle firstClock = vpi_handle(vpiClockingEvent, first);
  vpiHandle secondClock = vpi_handle(vpiClockingEvent, second);
  ASSERT_NE(firstClock, nullptr);
  ASSERT_NE(secondClock, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, firstClock), vpiPosedgeOp);
  EXPECT_EQ(vpi_get(vpiOpType, secondClock), vpiNegedgeOp);

  vpiHandle body = vpi_handle(vpiExpr, first);
  vpiHandle last = vpi_handle(vpiExpr, second);
  ASSERT_NE(body, nullptr);
  ASSERT_NE(last, nullptr);
  EXPECT_EQ(vpi_compare_objects(last, signal), 1);
  EXPECT_EQ(vpi_get(vpiOpType, body), vpiCycleDelayOp);
  vpiHandle local = vpi_iterate(vpiOperand, body);
  ASSERT_NE(local, nullptr);
  vpiHandle lhs = vpi_scan(local);
  vpiHandle rhs = vpi_scan(local);
  vpiHandle minimum = vpi_scan(local);
  vpiHandle maximum = vpi_scan(local);
  ASSERT_NE(lhs, nullptr);
  ASSERT_NE(rhs, nullptr);
  ASSERT_NE(minimum, nullptr);
  ASSERT_NE(maximum, nullptr);
  EXPECT_EQ(vpi_compare_objects(lhs, signal), 1);
  EXPECT_EQ(vpi_compare_objects(rhs, signal), 1);
  EXPECT_EQ(integerValue(minimum), 2);
  EXPECT_EQ(integerValue(maximum), 3);
  EXPECT_EQ(vpi_scan(local), nullptr);
  const char *spelling = vpi_get_str(vpiDecompile, negation);
  ASSERT_NE(spelling, nullptr);
  EXPECT_NE(std::string_view(spelling).find("strong("), std::string_view::npos);
  EXPECT_NE(std::string_view(spelling).find("##["), std::string_view::npos);
  EXPECT_NE(std::string_view(spelling).find(" ##1 @("), std::string_view::npos);
  for (vpiHandle handle :
       {declaration, signal, spec, negation, multiclock, first, second,
        firstClock, secondClock, body, last, lhs, rhs, minimum, maximum})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsHandoffOnFirstClockedSequence) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getExpressionNodeCount();
       ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getExpressionNodeOffset() +
                     index * ExpressionNodeLayout.size;
    ExpressionNodeView segment(bytes);
    if (segment.getKind() != vpiClockedSeq ||
        segment.getFrozenValueIndex() != UINT32_MAX)
      continue;
    ExpressionNodeWriter(bytes).setFrozenValueIndex(
        clockedSequenceStrictHandoff);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing clocked sequence fixture";
}

TEST(GeneratedVPIStaticArrays, ReadsMatchAssignmentsOnAnExactOperandUse) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.matched_seq";
  char signalName[] = "top.generated[-3].flags";
  vpiHandle declaration = vpi_handle_by_name(name, nullptr);
  vpiHandle signal = vpi_handle_by_name(signalName, nullptr);
  ASSERT_NE(declaration, nullptr);
  ASSERT_NE(signal, nullptr);
  vpiHandle subject = vpi_handle(vpiExpr, declaration);
  ASSERT_NE(subject, nullptr);
  EXPECT_EQ(vpi_get(vpiType, subject), vpiReg);
  EXPECT_EQ(vpi_compare_objects(subject, signal), 1);
  EXPECT_STREQ(vpi_get_str(vpiName, subject), "flags");
  EXPECT_EQ(integerValue(subject), integerValue(signal));
  EXPECT_EQ(vpi_iterate(vpiMatchItem, signal), nullptr);
  EXPECT_EQ(vpi_iterate(vpiOperand, subject), nullptr);
  vpiHandle variables = vpi_iterate(vpiVariables, declaration);
  ASSERT_NE(variables, nullptr);
  vpiHandle local = vpi_scan(variables);
  ASSERT_NE(local, nullptr);
  EXPECT_EQ(vpi_scan(variables), nullptr);

  vpiHandle items = vpi_iterate(vpiMatchItem, subject);
  ASSERT_NE(items, nullptr);
  vpiHandle use = vpi_handle(vpiUse, items);
  ASSERT_NE(use, nullptr);
  vpiHandle repeated = vpi_iterate(vpiMatchItem, use);
  ASSERT_NE(repeated, nullptr);
  for (unsigned index = 0; index != 2; ++index) {
    vpiHandle item = vpi_scan(repeated);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(vpi_release_handle(item), 1);
  }
  EXPECT_EQ(vpi_scan(repeated), nullptr);
  vpiHandle assignment = vpi_scan(items);
  vpiHandle increment = vpi_scan(items);
  ASSERT_NE(assignment, nullptr);
  ASSERT_NE(increment, nullptr);
  EXPECT_EQ(vpi_scan(items), nullptr);
  EXPECT_EQ(vpi_get(vpiType, assignment), vpiAssignment);
  EXPECT_EQ(vpi_get(vpiType, increment), vpiAssignment);
  EXPECT_EQ(vpi_get(vpiOpType, assignment), vpiAssignmentOp);
  EXPECT_EQ(vpi_get(vpiOpType, increment), vpiPostIncOp);
  EXPECT_EQ(vpi_get(vpiBlocking, assignment), 1);
  vpiHandle assigned = vpi_handle(vpiLhs, assignment);
  vpiHandle updated = vpi_handle(vpiLhs, increment);
  vpiHandle written = vpi_handle(vpiRhs, assignment);
  ASSERT_NE(assigned, nullptr);
  ASSERT_NE(updated, nullptr);
  ASSERT_NE(written, nullptr);
  EXPECT_EQ(vpi_compare_objects(assigned, local), 1);
  EXPECT_EQ(vpi_compare_objects(updated, local), 1);
  EXPECT_EQ(integerValue(written), 42);
  EXPECT_EQ(vpi_handle(vpiRhs, increment), nullptr);
  const char *text = vpi_get_str(vpiDecompile, subject);
  ASSERT_NE(text, nullptr);
  EXPECT_NE(std::string_view(text).find(" = "), std::string_view::npos);
  EXPECT_NE(std::string_view(text).find("++"), std::string_view::npos);
  for (vpiHandle handle : {declaration, signal, subject, use, local, assignment,
                           increment, assigned, updated, written})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsIncorrectMatchAssignmentArity) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getExpressionNodeCount();
       ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getExpressionNodeOffset() +
                     index * ExpressionNodeLayout.size;
    ExpressionNodeView operation(bytes);
    if (operation.getKind() != vpiAssignment ||
        operation.getCode() != vpiPostIncOp)
      continue;
    ExpressionNodeWriter(bytes).setCode(vpiAssignmentOp);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing match increment fixture";
}

TEST(GeneratedVPIStaticArrays, ReusesCompiledMatchCallOccurrencesInOrder) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.compiled_match";
  vpiHandle declaration = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(declaration, nullptr);
  vpiHandle subject = vpi_handle(vpiExpr, declaration);
  ASSERT_NE(subject, nullptr);
  vpiHandle items = vpi_iterate(vpiMatchItem, subject);
  ASSERT_NE(items, nullptr);
  vpiHandle first = vpi_scan(items);
  vpiHandle second = vpi_scan(items);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(vpi_get(vpiType, first), vpiSysTaskCall);
  EXPECT_EQ(vpi_get(vpiType, second), vpiSysTaskCall);
  EXPECT_STREQ(vpi_get_str(vpiName, first), "$display");
  EXPECT_STREQ(vpi_get_str(vpiName, second), "$display");
  EXPECT_EQ(vpi_compare_objects(first, second), 0);
  EXPECT_EQ(vpi_scan(items), nullptr);

  talos_rt_design_cursor_v1 owner{};
  ASSERT_EQ(talos_rt_cached_design_lookup(
                fixture.context, reinterpret_cast<const uint8_t *>(name),
                sizeof(name) - 1, &owner),
            TALOS_RT_OK);
  VPIRelationRange relation;
  ASSERT_EQ(talos_rt_cached_vpi_relation_range(fixture.context, owner, vpiExpr,
                                               false, &relation),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 projection{};
  uint32_t kind = 0;
  bool statement = false;
  ASSERT_EQ(talos_rt_cached_vpi_relation_target(fixture.context, relation.first,
                                                &projection, &kind, &statement),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_cached_vpi_relation_range(fixture.context, projection,
                                               vpiMatchItem, true, &relation),
            TALOS_RT_OK);
  ASSERT_EQ(relation.count, 2u);
  for (uint32_t ordinal = 0; ordinal != relation.count; ++ordinal) {
    talos_rt_design_cursor_v1 site{}, target{};
    uint64_t codeUnit = 0;
    ASSERT_EQ(talos_rt_cached_vpi_call(fixture.context, ordinal + 1, &site,
                                       &codeUnit, &statement),
              TALOS_RT_OK);
    EXPECT_FALSE(statement);
    ASSERT_EQ(talos_rt_cached_vpi_relation_target(fixture.context,
                                                  relation.first + ordinal,
                                                  &target, &kind, &statement),
              TALOS_RT_OK);
    EXPECT_EQ(target.offset, site.offset);
    EXPECT_EQ(kind, vpiSysTaskCall);
    EXPECT_FALSE(statement);
  }
  for (vpiHandle handle : {declaration, subject, first, second})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsMatchCallLeafWithAnInvalidShape) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getExpressionLeafShapeCount();
       ++index) {
    uint8_t *bytes = image.bytes.data() +
                     directory.getExpressionLeafShapeOffset() +
                     index * ExpressionLeafShapeLayout.size;
    if (ExpressionLeafShapeView(bytes).getKind() != vpiSysTaskCall)
      continue;
    ExpressionLeafShapeWriter(bytes).setKind(vpiSysFuncCall);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing system task match call fixture";
}

// IEEE 1800-2023 16.11 and 37.54: only a projected match-item call carries
// the match-item flag, and validation requires a projection to claim every
// flagged call.
TEST(GeneratedVPIStaticArrays, RejectsUnclaimedMatchCallSite) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  ASSERT_EQ(directory.getCallSiteBindingCount(), 3u);
  uint8_t *unprojected = image.bytes.data() +
                         directory.getCallSiteBindingOffset() +
                         2 * CallSiteBindingLayout.size;
  ASSERT_EQ(CallSiteBindingView(unprojected).getID(), 3u);
  EXPECT_EQ(CallSiteBindingView(unprojected).getFlags(), 0u);
  CallSiteBindingWriter(unprojected).setFlags(callSiteSequenceMatchItem);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, RejectsUnmarkedAndReusedMatchCallSites) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  ASSERT_EQ(directory.getCallSiteBindingCount(), 3u);
  uint8_t *first = image.bytes.data() + directory.getCallSiteBindingOffset();
  CallSiteBindingView a(first), b(first + CallSiteBindingLayout.size);
  ASSERT_EQ(a.getFlags(), callSiteSequenceMatchItem);
  ASSERT_EQ(b.getFlags(), callSiteSequenceMatchItem);
  CallSiteBindingWriter(first).setFlags(0);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
  CallSiteBindingWriter(first).setFlags(callSiteSequenceMatchItem);

  constexpr uint32_t physicalObjectLeaf = UINT32_C(1) << 30;
  uint32_t firstTarget =
      physicalObjectLeaf | unpackTableIndex(a.getObjectIndexAndTable());
  uint32_t secondTarget =
      physicalObjectLeaf | unpackTableIndex(b.getObjectIndexAndTable());
  for (uint64_t index = 0; index != directory.getExpressionLeafCount();
       ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getExpressionLeafOffset() +
                     index * ExpressionLeafLayout.size;
    if (ExpressionLeafView(bytes).getTarget() != secondTarget)
      continue;
    ExpressionLeafWriter(bytes).setTarget(firstTarget);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing second system task match call target";
}

TEST(GeneratedVPIStaticArrays, TraversesDeclarativeClockingEventControl) {
  VPIContext fixture;
  fixture.start();
  char blockName[] = "top.clocking";
  char eventName[] = "top.event";
  vpiHandle block = vpi_handle_by_name(blockName, nullptr);
  vpiHandle event = vpi_handle_by_name(eventName, nullptr);
  ASSERT_NE(block, nullptr);
  ASSERT_NE(event, nullptr);
  vpiHandle control = vpi_handle(vpiClockingEvent, block);
  ASSERT_NE(control, nullptr);
  EXPECT_EQ(vpi_get(vpiType, control), vpiEventControl);
  EXPECT_EQ(vpi_get(vpiLineNo, control), 5);
  EXPECT_STREQ(vpi_get_str(vpiFile, control), "clocking.sv");
  vpiHandle condition = vpi_handle(vpiCondition, control);
  ASSERT_NE(condition, nullptr);
  EXPECT_EQ(vpi_compare_objects(condition, event), 1);
  EXPECT_EQ(vpi_handle(vpiStmt, control), nullptr);
  for (vpiHandle handle : {block, event, control, condition})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsClockingEventControlWithoutCondition) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getExpressionNodeCount();
       ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getExpressionNodeOffset() +
                     index * ExpressionNodeLayout.size;
    if (ExpressionNodeView(bytes).getKind() != vpiEventControl)
      continue;
    ExpressionNodeWriter(bytes).setOperandCount(0);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing declarative event control fixture";
}

TEST(GeneratedVPIStaticArrays,
     ResolvesClockingSelectionsWithOneLocalGlobalRow) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  unsigned globals = 0;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    RelationView row(image.bytes.data() + header.getRelationOffset() +
                     index * RelationLayout.size);
    globals += row.getSelector() == vpiGlobalClocking;
  }
  EXPECT_EQ(globals, 1u);

  VPIContext fixture;
  fixture.start();
  char topName[] = "top", childName[] = "top.m[1][-1]";
  char defaultName[] = "top.clocking", globalName[] = "top.global_clocking";
  auto top = vpi_handle_by_name(topName, nullptr);
  auto child = vpi_handle_by_name(childName, nullptr);
  auto expectedDefault = vpi_handle_by_name(defaultName, nullptr);
  auto expectedGlobal = vpi_handle_by_name(globalName, nullptr);
  ASSERT_NE(top, nullptr);
  ASSERT_NE(child, nullptr);
  ASSERT_NE(expectedDefault, nullptr);
  ASSERT_NE(expectedGlobal, nullptr);
  auto selected = vpi_handle(vpiDefaultClocking, top);
  auto local = vpi_handle(vpiGlobalClocking, top);
  auto inherited = vpi_handle(vpiGlobalClocking, child);
  ASSERT_NE(selected, nullptr);
  ASSERT_NE(local, nullptr);
  ASSERT_NE(inherited, nullptr);
  EXPECT_EQ(vpi_compare_objects(selected, expectedDefault), 1);
  EXPECT_EQ(vpi_compare_objects(local, expectedGlobal), 1);
  EXPECT_EQ(vpi_compare_objects(inherited, expectedGlobal), 1);
  EXPECT_EQ(vpi_handle(vpiDefaultClocking, child), nullptr);
  for (vpiHandle handle : {top, child, expectedDefault, expectedGlobal,
                           selected, local, inherited})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsGlobalClockingFromGenerateScope) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  uint8_t *global = nullptr;
  std::optional<uint32_t> generatedClock;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    uint8_t *bytes = image.bytes.data() + header.getRelationOffset() +
                     index * RelationLayout.size;
    RelationView row(bytes);
    if (row.getSelector() == vpiGlobalClocking)
      global = bytes;
    if (row.getSelector() == vpiClockingBlock &&
        unpackRelationSourceKind(row.getSourceKindAndTable()) == vpiGenScope)
      generatedClock = row.getTargetIndexAndTable();
  }
  ASSERT_NE(global, nullptr);
  ASSERT_TRUE(generatedClock);
  RelationWriter(global).setTargetIndexAndTable(*generatedClock);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, ClockingIOUsesLocalNamesAndExactSignals) {
  VPIContext fixture;
  fixture.start();
  vpiHandle bindings[2]{};
  const char *clocks[] = {"top.clocking", "top.conditional.cb"};
  const char *signals[] = {"top.generated[-3].flags", "top.conditional.value"};
  for (unsigned i = 0; i != 2; ++i) {
    auto block = vpi_handle_by_name(const_cast<char *>(clocks[i]), nullptr);
    auto signal = vpi_handle_by_name(const_cast<char *>(signals[i]), nullptr);
    ASSERT_NE(block, nullptr);
    ASSERT_NE(signal, nullptr);
    auto members = vpi_iterate(vpiClockingIODecl, block);
    ASSERT_NE(members, nullptr);
    auto io = vpi_scan(members);
    ASSERT_NE(io, nullptr);
    bindings[i] = io;
    EXPECT_EQ(vpi_scan(members), nullptr);
    EXPECT_EQ(vpi_get(vpiType, io), vpiClockingIODecl);
    EXPECT_EQ(vpi_get(vpiDirection, io), i ? vpiInout : vpiInput);
    EXPECT_STREQ(vpi_get_str(vpiName, io), "sample.dot");
    auto expression = vpi_handle(vpiExpr, io);
    ASSERT_NE(expression, nullptr);
    EXPECT_EQ(vpi_compare_objects(expression, signal), 1);
    for (vpiHandle handle : {block, signal, expression})
      EXPECT_EQ(vpi_release_handle(handle), 1);
  }
  EXPECT_EQ(vpi_compare_objects(bindings[0], bindings[1]), 0);
  for (vpiHandle binding : bindings)
    EXPECT_EQ(vpi_release_handle(binding), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsClockingIOWithoutDirection) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t i = 0; i != directory.getStaticObjectCount(); ++i) {
    auto *row = image.bytes.data() + directory.getStaticObjectOffset() +
                i * StaticObjectLayout.size;
    StaticObjectView object(row);
    if (object.getVPIKind() != vpiClockingIODecl)
      continue;
    StaticObjectWriter(row).setFlags(object.getFlags() &
                                     ~assertionFormalDirectionMask);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing compact clocking IO fixture";
}

TEST(GeneratedVPIStaticArrays, ReadsPackedClockingEdges) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.clocking";
  vpiHandle block = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(block, nullptr);
  EXPECT_EQ(vpi_get(vpiInputEdge, block), vpiNegedge);
  EXPECT_EQ(vpi_get(vpiOutputEdge, block), vpiAnyEdge);
  vpiHandle members = vpi_iterate(vpiClockingIODecl, block);
  ASSERT_NE(members, nullptr);
  vpiHandle input = vpi_scan(members);
  ASSERT_NE(input, nullptr);
  EXPECT_EQ(vpi_get(vpiInputEdge, input), vpiPosedge);
  EXPECT_EQ(vpi_get(vpiOutputEdge, input), vpiNoEdge);
  EXPECT_EQ(vpi_scan(members), nullptr);
  EXPECT_EQ(vpi_release_handle(input), 1);
  EXPECT_EQ(vpi_release_handle(block), 1);
  char legacyName[] = "top.conditional.cb";
  vpiHandle legacy = vpi_handle_by_name(legacyName, nullptr);
  ASSERT_NE(legacy, nullptr);
  EXPECT_EQ(vpi_get(vpiInputEdge, legacy), vpiUndefined);
  EXPECT_EQ(vpi_release_handle(legacy), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsClockingEdgeWithoutPresenceBit) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t i = 0; i != directory.getStaticObjectCount(); ++i) {
    auto *row = image.bytes.data() + directory.getStaticObjectOffset() +
                i * StaticObjectLayout.size;
    StaticObjectView object(row);
    if (object.getVPIKind() != vpiClockingBlock ||
        clockingEdgeField(object.getFlags(), vpiInputEdge) !=
            encodeClockingEdge(vpiInputEdge, vpiNegedge))
      continue;
    StaticObjectWriter(row).setFlags(object.getFlags() & ~clockingEdgePresent);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing packed clocking edge fixture";
}

TEST(GeneratedVPIStaticArrays, RejectsClockingEdgeForAbsentDirection) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t i = 0; i != directory.getStaticObjectCount(); ++i) {
    auto *row = image.bytes.data() + directory.getStaticObjectOffset() +
                i * StaticObjectLayout.size;
    StaticObjectView object(row);
    if (object.getVPIKind() != vpiClockingIODecl ||
        decodeAssertionFormalDirection(object.getFlags()) != vpiInput)
      continue;
    StaticObjectWriter(row).setFlags(
        object.getFlags() | encodeClockingEdge(vpiOutputEdge, vpiPosedge));
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing packed input clocking fixture";
}

TEST(GeneratedVPIStaticArrays, ReadsOneStepFromDeclarativeClockingDelay) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.clocking";
  vpiHandle block = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(block, nullptr);
  vpiHandle control = vpi_handle(vpiInputSkew, block);
  ASSERT_NE(control, nullptr);
  EXPECT_EQ(vpi_get(vpiType, control), vpiDelayControl);
  EXPECT_EQ(vpi_get(vpiLineNo, control), 6);
  EXPECT_EQ(vpi_handle(vpiStmt, control), nullptr);
  vpiHandle delay = vpi_handle(vpiDelay, control);
  ASSERT_NE(delay, nullptr);
  EXPECT_EQ(vpi_get(vpiConstType, delay), vpiOneStepConst);
  EXPECT_STREQ(vpi_get_str(vpiDecompile, delay), "1step");
  s_vpi_value value{};
  value.format = vpiObjTypeVal;
  vpi_get_value(delay, &value);
  ASSERT_EQ(value.format, vpiTimeVal);
  ASSERT_NE(value.value.time, nullptr);
  EXPECT_EQ(value.value.time->type, vpiSimTime);
  EXPECT_EQ(value.value.time->high, 0u);
  EXPECT_EQ(value.value.time->low, 1u);
  for (vpiHandle handle : {block, control, delay})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsClockingDelayWithoutValue) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t i = 0; i != directory.getExpressionNodeCount(); ++i) {
    auto *bytes = image.bytes.data() + directory.getExpressionNodeOffset() +
                  i * ExpressionNodeLayout.size;
    if (ExpressionNodeView(bytes).getKind() != vpiDelayControl)
      continue;
    ExpressionNodeWriter(bytes).setOperandCount(0);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing declarative clocking delay fixture";
}

TEST(GeneratedVPIStaticArrays, RejectsNegativeBorrowedClockingDelay) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  std::optional<uint32_t> parameter;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    RelationView relation(image.bytes.data() + header.getRelationOffset() +
                          i * RelationLayout.size);
    if (relation.getSelector() == vpiOutputSkew)
      parameter = relation.getTargetIndexAndTable();
  }
  ASSERT_TRUE(parameter);
  for (uint64_t i = 0; i != directory.getFrozenValueBindingCount(); ++i) {
    FrozenValueBindingView binding(image.bytes.data() +
                                   directory.getFrozenValueBindingOffset() +
                                   i * FrozenValueBindingLayout.size);
    if (binding.getSourceIndexAndTable() != *parameter)
      continue;
    FrozenValueView value(
        image.bytes.data() + directory.getFrozenValueOffset() +
        uint64_t(binding.getValue()) * FrozenValueLayout.size);
    ASSERT_EQ(value.getBitWidth(), 32u);
    put32(image.bytes,
          directory.getFrozenValuePayloadOffset() + value.getPayloadOffset(),
          UINT32_MAX);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing borrowed skew parameter";
}

TEST(GeneratedVPIStaticArrays, ReadsSelectedClockingDelayAndAllTimingOperands) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.clocking";
  char inactiveName[] = "top.conditional.value";
  auto block = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(block, nullptr);
  auto control = vpi_handle(vpiOutputSkew, block);
  ASSERT_NE(control, nullptr);
  auto expression = vpi_handle(vpiDelay, control);
  ASSERT_NE(expression, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, expression), vpiMinTypMaxOp);
  auto operands = vpi_iterate(vpiOperand, expression);
  ASSERT_NE(operands, nullptr);
  auto minimum = vpi_scan(operands);
  auto typical = vpi_scan(operands);
  auto maximum = vpi_scan(operands);
  ASSERT_NE(minimum, nullptr);
  ASSERT_NE(typical, nullptr);
  ASSERT_NE(maximum, nullptr);
  EXPECT_EQ(vpi_scan(operands), nullptr);
  auto inactive = vpi_handle_by_name(inactiveName, nullptr);
  ASSERT_NE(inactive, nullptr);
  EXPECT_EQ(vpi_compare_objects(inactive, minimum), 1);
  s_vpi_value value{vpiIntVal, {}};
  value.value.integer = -1;
  vpi_get_value(expression, &value);
  EXPECT_EQ(value.value.integer, 7);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  vpi_get_value(maximum, &value);
  EXPECT_EQ(value.value.integer, 9);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (auto handle :
       {block, control, expression, inactive, minimum, typical, maximum})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsClockingDelayWithInvalidTimingPhase) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t i = 0; i != directory.getExpressionNodeCount(); ++i) {
    auto *bytes = image.bytes.data() + directory.getExpressionNodeOffset() +
                  i * ExpressionNodeLayout.size;
    if (ExpressionNodeView(bytes).getCode() != vpiMinTypMaxOp)
      continue;
    for (uint32_t phase : {1u, 4u}) {
      // Phase 1 selects a live variable. Phase 4 is outside the triplet.
      ExpressionNodeWriter(bytes).setFrozenValueIndex(phase);
      image.seal();
      EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
                TALOS_RT_INVALID_DESIGN);
    }
    return;
  }
  FAIL() << "missing compact min/typ/max operation";
}

TEST(GeneratedVPIStaticArrays, ReadsClockingTimeLiteralAsRealtime) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.clocking";
  auto block = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(block, nullptr);
  auto members = vpi_iterate(vpiClockingIODecl, block);
  ASSERT_NE(members, nullptr);
  auto io = vpi_scan(members);
  ASSERT_NE(io, nullptr);
  EXPECT_EQ(vpi_scan(members), nullptr);
  auto control = vpi_handle(vpiInputSkew, io);
  ASSERT_NE(control, nullptr);
  auto literal = vpi_handle(vpiDelay, control);
  ASSERT_NE(literal, nullptr);
  EXPECT_EQ(vpi_get(vpiType, literal), vpiConstant);
  EXPECT_EQ(vpi_get(vpiConstType, literal), vpiTimeConst);
  EXPECT_STREQ(vpi_get_str(vpiDecompile, literal), "100ps");
  s_vpi_value value{vpiObjTypeVal, {}};
  vpi_get_value(literal, &value);
  ASSERT_EQ(value.format, vpiRealVal);
  EXPECT_DOUBLE_EQ(value.value.real, 0.1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (auto handle : {block, io, control, literal})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsMalformedClockingTimeLiteral) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t i = 0; i != directory.getFrozenValueCount(); ++i) {
    auto *bytes = image.bytes.data() + directory.getFrozenValueOffset() +
                  i * FrozenValueLayout.size;
    FrozenValueView value(bytes);
    if (value.getKindAndFlags() != uint32_t(FrozenValueKind::TimeLiteral))
      continue;
    uint32_t spelling = value.getReserved();
    FrozenValueWriter(bytes).setReserved(0);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    FrozenValueWriter(bytes).setReserved(spelling);
    put64(image.bytes,
          directory.getFrozenValuePayloadOffset() + value.getPayloadOffset(),
          UINT64_C(0x7ff0000000000000)); // Positive infinity.
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing frozen time literal";
}

TEST(GeneratedVPIStaticArrays,
     ReadsRealtimeSelectionAndKeepsIntegralAlternatives) {
  VPIContext fixture;
  fixture.start();
  char name[] = "top.conditional.cb";
  auto block = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(block, nullptr);
  auto delay = vpi_handle(vpiOutputSkew, block);
  ASSERT_NE(delay, nullptr);
  auto operation = vpi_handle(vpiDelay, delay);
  ASSERT_NE(operation, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, operation), vpiMinTypMaxOp);
  auto operands = vpi_iterate(vpiOperand, operation);
  ASSERT_NE(operands, nullptr);
  auto minimum = vpi_scan(operands);
  auto typical = vpi_scan(operands);
  auto maximum = vpi_scan(operands);
  ASSERT_NE(minimum, nullptr);
  ASSERT_NE(typical, nullptr);
  ASSERT_NE(maximum, nullptr);
  EXPECT_EQ(vpi_scan(operands), nullptr);
  EXPECT_EQ(vpi_get(vpiConstType, minimum), vpiIntConst);
  EXPECT_EQ(vpi_get(vpiConstType, typical), vpiTimeConst);
  EXPECT_EQ(vpi_get(vpiConstType, maximum), vpiIntConst);
  s_vpi_value value{vpiObjTypeVal, {}};
  vpi_get_value(operation, &value);
  ASSERT_EQ(value.format, vpiRealVal);
  EXPECT_DOUBLE_EQ(value.value.real, 0.1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (auto handle : {block, delay, operation, minimum, typical, maximum})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays,
     RejectsTimingPhaseWithDifferentValueRepresentation) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t i = 0; i != directory.getExpressionNodeCount(); ++i) {
    auto *bytes = image.bytes.data() + directory.getExpressionNodeOffset() +
                  i * ExpressionNodeLayout.size;
    ExpressionNodeView node(bytes);
    if (node.getCode() != vpiMinTypMaxOp || node.getKind() != vpiOperation)
      continue;
    SemanticTypeView type(
        image.bytes.data() + directory.getSemanticTypeOffset() +
        uint64_t(node.getSemanticTypeIndex()) * SemanticTypeLayout.size);
    if ((type.getKindAndFlags() & 0xff) != TALOS_RT_DESIGN_SEMANTIC_REALTIME)
      continue;
    ExpressionNodeWriter(bytes).setFrozenValueIndex(
        1); // The minimum is integral.
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing realtime timing selection";
}

TEST(GeneratedVPIStaticArrays, RejectsClockingIOWithTwoOwners) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  std::optional<uint32_t> firstTarget;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    auto *row = image.bytes.data() + header.getRelationOffset() +
                i * RelationLayout.size;
    RelationView relation(row);
    if (relation.getSelector() != vpiClockingIODecl)
      continue;
    if (!firstTarget) {
      firstTarget = relation.getTargetIndexAndTable();
      continue;
    }
    RelationWriter(row).setTargetIndexAndTable(*firstTarget);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing second clocking IO owner fixture";
}

TEST(GeneratedVPIStaticArrays, RejectsMatchWritesToAnotherSequenceLocal) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getExpressionRootBindingCount();
       ++index) {
    ExpressionRootBindingView root(
        image.bytes.data() + directory.getExpressionRootBindingOffset() +
        index * ExpressionRootBindingLayout.size);
    if (root.getTemplateIndex() >= directory.getExpressionTemplateCount())
      continue;
    ExpressionTemplateView recipe(
        image.bytes.data() + directory.getExpressionTemplateOffset() +
        root.getTemplateIndex() * ExpressionTemplateLayout.size);
    for (uint32_t ordinal = 0; ordinal != recipe.getNodeCount(); ++ordinal) {
      ExpressionNodeView node(
          image.bytes.data() + directory.getExpressionNodeOffset() +
          (recipe.getFirstNode() + ordinal) * ExpressionNodeLayout.size);
      if (node.getKind() != vpiAssignment)
        continue;
      ExpressionOperandView lhs(
          image.bytes.data() + directory.getExpressionOperandOffset() +
          (recipe.getFirstOperand() + node.getFirstOperand()) *
              ExpressionOperandLayout.size);
      constexpr uint32_t leafFlag = UINT32_C(1) << 31;
      ASSERT_NE(lhs.getTarget() & leafFlag, 0u);
      uint8_t *leaf = image.bytes.data() + directory.getExpressionLeafOffset() +
                      (root.getFirstLeaf() + (lhs.getTarget() & ~leafFlag)) *
                          ExpressionLeafLayout.size;
      uint32_t target = ExpressionLeafView(leaf).getTarget();
      constexpr uint32_t staticTag = UINT32_C(3) << 30;
      ASSERT_EQ(target & staticTag, staticTag);
      for (uint32_t local = 0; local != directory.getStaticObjectCount(); ++local) {
        StaticObjectView candidate(
            image.bytes.data() + directory.getStaticObjectOffset() +
            local * StaticObjectLayout.size);
        uint32_t other = staticTag | local;
        if (other == target || candidate.getVPIKind() != vpiIntVar ||
            !(candidate.getFlags() & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL))
          continue;
        // All assertion-local int leaves in this fixture share the exact
        // semantic type. The alternate target only changes lexical ownership.
        ExpressionLeafWriter(leaf).setTarget(other);
        image.seal();
        EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
                  TALOS_RT_INVALID_DESIGN);
        return;
      }
    }
  }
  FAIL() << "missing foreign assertion local fixture";
}

TEST(GeneratedVPIStaticArrays, RejectsSequenceDirectionOnPropertyFormal) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getStaticObjectCount(); ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getStaticObjectOffset() +
                     index * StaticObjectLayout.size;
    if (StaticObjectView(bytes).getVPIKind() != vpiPropFormalDecl)
      continue;
    StaticObjectWriter(bytes).setFlags(
        encodeAssertionFormalDirection(vpiOutput));
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing property formal fixture";
}

TEST(GeneratedVPIStaticArrays, RejectsDefaultOnOutputSequenceFormal) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  for (uint64_t index = 0; index != directory.getExpressionRootBindingCount();
       ++index) {
    ExpressionRootBindingView root(image.bytes.data() +
                                   directory.getExpressionRootBindingOffset() +
                                   index * ExpressionRootBindingLayout.size);
    uint32_t owner = root.getOwnerIndexAndTable();
    if (root.getSelector() != vpiExpr ||
        unpackTableIndexKind(owner) != TableKind::StaticObject)
      continue;
    uint8_t *bytes = image.bytes.data() + directory.getStaticObjectOffset() +
                     unpackTableIndex(owner) * StaticObjectLayout.size;
    if (StaticObjectView(bytes).getVPIKind() != vpiSeqFormalDecl)
      continue;
    StaticObjectWriter(bytes).setFlags(
        encodeAssertionFormalDirection(vpiOutput));
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    return;
  }
  FAIL() << "missing sequence formal default fixture";
}

TEST(GeneratedVPIStaticArrays, PreservesRepeatedPropertyActualSlots) {
  VPIContext fixture;
  fixture.start();
  char scopeName[] = "top.conditional";
  char signalName[] = "top.generated[-3].flags";
  vpiHandle scope = vpi_handle_by_name(scopeName, nullptr);
  vpiHandle signal = vpi_handle_by_name(signalName, nullptr);
  ASSERT_NE(scope, nullptr);
  ASSERT_NE(signal, nullptr);
  vpiHandle inventory = vpi_iterate(vpiAssertion, scope);
  ASSERT_NE(inventory, nullptr);
  vpiHandle call = nullptr;
  while (vpiHandle item = vpi_scan(inventory)) {
    if (vpi_get(vpiType, item) == vpiPropertyInst) {
      ASSERT_EQ(call, nullptr);
      call = item;
    } else {
      EXPECT_EQ(vpi_release_handle(item), 1);
    }
  }
  ASSERT_NE(call, nullptr);
  vpiHandle arguments = vpi_iterate(vpiArgument, call);
  ASSERT_NE(arguments, nullptr);
  for (unsigned ordinal = 0; ordinal != 2; ++ordinal) {
    vpiHandle actual = vpi_scan(arguments);
    ASSERT_NE(actual, nullptr);
    EXPECT_EQ(vpi_compare_objects(actual, signal), 1);
    EXPECT_EQ(vpi_release_handle(actual), 1);
  }
  vpiHandle last = vpi_scan(arguments);
  ASSERT_NE(last, nullptr);
  EXPECT_EQ(vpi_get(vpiType, last), vpiConstant);
  EXPECT_EQ(integerValue(last), 5);
  EXPECT_EQ(vpi_scan(arguments), nullptr);
  for (vpiHandle handle : {scope, signal, call, last})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsWrongPropertyActualCount) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  uint32_t call = UINT32_MAX;
  for (uint64_t index = 0; index < directory.getExpressionRootBindingCount();
       ++index) {
    ExpressionRootBindingView root(image.bytes.data() +
                                   directory.getExpressionRootBindingOffset() +
                                   index * ExpressionRootBindingLayout.size);
    if (root.getSelector() == vpiArgument) {
      call = root.getOwnerIndexAndTable();
      break;
    }
  }
  ASSERT_NE(call, UINT32_MAX);
  constexpr uint8_t shortDeclaration[] = "top.other_prop";
  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&image.execution, shortDeclaration,
                                      sizeof(shortDeclaration) - 1, &cursor),
            TALOS_RT_OK);
  ASSERT_GE(cursor.offset, directory.getStaticObjectOffset());
  uint64_t offset = cursor.offset - directory.getStaticObjectOffset();
  ASSERT_EQ(offset % StaticObjectLayout.size, 0u);
  uint32_t other = 0;
  ASSERT_LT(offset / StaticObjectLayout.size, directory.getStaticObjectCount());
  ASSERT_TRUE(tryPackTableIndex(TableKind::StaticObject,
                                offset / StaticObjectLayout.size, other));

  bool changed = false;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    auto *bytes = image.bytes.data() + header.getRelationOffset() +
                  index * RelationLayout.size;
    RelationView row(bytes);
    if (row.getSelector() != vpiPropertyDecl ||
        unpackRelationSourceTable(row.getSourceKindAndTable()) !=
            unpackTableIndexKind(call) ||
        row.getSourceIndex() != unpackTableIndex(call))
      continue;
    RelationWriter(bytes).setTargetIndexAndTable(other);
    changed = true;
    break;
  }
  ASSERT_TRUE(changed);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, RejectsPropertySpecWithTwoSourceOwners) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  uint32_t definitionSpec = UINT32_MAX;
  uint8_t *assertionProperty = nullptr;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    uint8_t *bytes = image.bytes.data() + header.getRelationOffset() +
                     index * RelationLayout.size;
    RelationView relation(bytes);
    uint16_t kind = unpackRelationSourceKind(relation.getSourceKindAndTable());
    if (kind == vpiPropertyDecl && relation.getSelector() == vpiPropertySpec)
      definitionSpec = relation.getTargetIndexAndTable();
    if (kind == vpiAssert && relation.getSelector() == vpiProperty)
      assertionProperty = bytes;
  }
  ASSERT_NE(definitionSpec, UINT32_MAX);
  ASSERT_NE(assertionProperty, nullptr);
  RelationWriter(assertionProperty).setTargetIndexAndTable(definitionSpec);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, RejectsUnlinkedPropertyInstances) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  uint32_t top = 0;
  ASSERT_TRUE(tryPackTableIndex(TableKind::Scope, 1, top));
  unsigned mutated = 0;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    uint8_t *bytes = image.bytes.data() + header.getRelationOffset() +
                     index * RelationLayout.size;
    RelationView relation(bytes);
    uint16_t kind = unpackRelationSourceKind(relation.getSourceKindAndTable());
    uint16_t selector = relation.getSelector();
    if ((kind != vpiCover || selector != vpiProperty) &&
        (kind != vpiPropertyInst || selector != vpiPropertyDecl))
      continue;
    // The replacement is a legal, same-instance relation independent of
    // property ownership. Root inventory still reaches every property call.
    uint32_t target = relation.getTargetIndexAndTable();
    RelationWriter(bytes).setSelector(vpiInstance);
    RelationWriter(bytes).setTargetIndexAndTable(top);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
    RelationWriter(bytes).setSelector(selector);
    RelationWriter(bytes).setTargetIndexAndTable(target);
    ++mutated;
  }
  EXPECT_EQ(mutated, 3u);
}

TEST(GeneratedVPIStaticArrays, ReadsConcurrentAssertionClockExpression) {
  VPIContext fixture;
  fixture.start();

  char assertionName[] = "top.check";
  vpiHandle assertion = vpi_handle_by_name(assertionName, nullptr);
  ASSERT_NE(assertion, nullptr);
  vpiHandle clock = vpi_handle(vpiClockingEvent, assertion);
  ASSERT_NE(clock, nullptr);
  EXPECT_EQ(vpi_get(vpiType, clock), vpiOperation);
  EXPECT_EQ(vpi_get(vpiOpType, clock), vpiPosedgeOp);
  vpiHandle iterator = vpi_iterate(vpiOperand, clock);
  ASSERT_NE(iterator, nullptr);
  vpiHandle operand = vpi_scan(iterator);
  ASSERT_NE(operand, nullptr);
  char signalName[] = "top.generated[-3].flags";
  vpiHandle signal = vpi_handle_by_name(signalName, nullptr);
  ASSERT_NE(signal, nullptr);
  EXPECT_EQ(vpi_compare_objects(operand, signal), 1);
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  for (vpiHandle handle : {assertion, clock, operand, signal})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, TraversesConcurrentAssertionActions) {
  VPIContext fixture;
  fixture.start();

  char named[] = "top.check";
  vpiHandle assertion = vpi_handle_by_name(named, nullptr);
  ASSERT_NE(assertion, nullptr);
  vpiHandle pass = vpi_handle(vpiStmt, assertion);
  vpiHandle fail = vpi_handle(vpiElseStmt, assertion);
  ASSERT_NE(pass, nullptr);
  ASSERT_NE(fail, nullptr);
  EXPECT_EQ(vpi_get(vpiType, pass), vpiNamedBegin);
  EXPECT_STREQ(vpi_get_str(vpiName, pass), "pass_action");
  EXPECT_EQ(vpi_get(vpiType, fail), vpiNullStmt);

  vpiHandle statements = vpi_iterate(vpiStmt, pass);
  ASSERT_NE(statements, nullptr);
  vpiHandle child = vpi_scan(statements);
  ASSERT_NE(child, nullptr);
  EXPECT_EQ(vpi_get(vpiType, child), vpiNullStmt);
  EXPECT_EQ(vpi_scan(statements), nullptr);
  vpiHandle scope = vpi_handle(vpiScope, child);
  ASSERT_NE(scope, nullptr);
  EXPECT_EQ(vpi_compare_objects(scope, pass), 1);

  char assumeName[] = "standalone.check";
  vpiHandle assume = vpi_handle_by_name(assumeName, nullptr);
  ASSERT_NE(assume, nullptr);
  EXPECT_EQ(vpi_get(vpiType, assume), vpiAssume);
  EXPECT_EQ(vpi_handle(vpiStmt, assume), nullptr);
  vpiHandle assumeElse = vpi_handle(vpiElseStmt, assume);
  ASSERT_NE(assumeElse, nullptr);
  EXPECT_EQ(vpi_get(vpiType, assumeElse), vpiNullStmt);
  for (vpiHandle handle :
       {assertion, pass, fail, child, scope, assume, assumeElse})
    EXPECT_EQ(vpi_release_handle(handle), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsConcurrentActionFromAnotherInstance) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  uint8_t *moduleElse = nullptr;
  uint8_t *programElse = nullptr;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    uint8_t *bytes = image.bytes.data() + header.getRelationOffset() +
                     index * RelationLayout.size;
    RelationView row(bytes);
    if (row.getSelector() != vpiElseStmt)
      continue;
    uint32_t kind = unpackRelationSourceKind(row.getSourceKindAndTable());
    if (kind == vpiAssert)
      moduleElse = bytes;
    if (kind == vpiAssume)
      programElse = bytes;
  }
  ASSERT_NE(moduleElse, nullptr);
  ASSERT_NE(programElse, nullptr);
  uint32_t moduleTarget = RelationView(moduleElse).getTargetIndexAndTable();
  uint32_t programTarget = RelationView(programElse).getTargetIndexAndTable();
  RelationWriter(moduleElse).setTargetIndexAndTable(programTarget);
  RelationWriter(programElse).setTargetIndexAndTable(moduleTarget);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, TraversesPackageAssertionInstance) {
  VPIContext fixture;
  fixture.start();

  // The first package has a synthesized reverse edge. The second uses a
  // matching explicitly supplied edge from the same immutable inventory.
  for (auto [name, kind] : {std::pair("checks::", vpiImmediateAssume),
                            std::pair("other::", vpiImmediateCover)}) {
    vpiHandle package = vpi_handle_by_name(const_cast<char *>(name), nullptr);
    ASSERT_NE(package, nullptr);
    ASSERT_EQ(vpi_get(vpiType, package), vpiPackage);
    vpiHandle inventory = vpi_iterate(vpiAssertion, package);
    ASSERT_NE(inventory, nullptr);
    vpiHandle assertion = vpi_scan(inventory);
    ASSERT_NE(assertion, nullptr);
    EXPECT_EQ(vpi_get(vpiType, assertion), kind);
    EXPECT_EQ(vpi_scan(inventory), nullptr);
    vpiHandle instance = vpi_handle(vpiInstance, assertion);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(vpi_compare_objects(instance, package), 1);
    EXPECT_EQ(vpi_release_handle(instance), 1);
    EXPECT_EQ(vpi_release_handle(assertion), 1);
    EXPECT_EQ(vpi_release_handle(package), 1);
  }
}

TEST(GeneratedVPIStaticArrays, RejectsWrongPackageAssertionInstance) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  constexpr char otherName[] = "other::";
  talos_rt_design_cursor_v1 other{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &image.execution, reinterpret_cast<const uint8_t *>(otherName),
                sizeof(otherName) - 1, &other),
            TALOS_RT_OK);
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  ASSERT_GE(other.offset, directory.getStaticObjectOffset());
  uint64_t otherOffset = other.offset - directory.getStaticObjectOffset();
  ASSERT_EQ(otherOffset % StaticObjectLayout.size, 0u);
  uint64_t otherIndex = otherOffset / StaticObjectLayout.size;
  ASSERT_LT(otherIndex, directory.getStaticObjectCount());
  uint32_t otherTarget = 0;
  ASSERT_TRUE(
      tryPackTableIndex(TableKind::StaticObject, otherIndex, otherTarget));

  uint8_t *reverse = nullptr;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    auto *bytes = image.bytes.data() + header.getRelationOffset() +
                  index * RelationLayout.size;
    RelationView row(bytes);
    uint32_t kind = unpackRelationSourceKind(row.getSourceKindAndTable());
    if (row.getSelector() != vpiInstance ||
        !vpiObjectSetContains(VPIObjectSetID::AssertionTargetObjects, kind))
      continue;
    // Only the root-owned assertions need explicit instance rows.
    if (kind == vpiImmediateCover) {
      EXPECT_EQ(row.getTargetIndexAndTable(), otherTarget);
      continue;
    }
    EXPECT_EQ(kind, vpiImmediateAssume);
    EXPECT_NE(row.getTargetIndexAndTable(), otherTarget);
    ASSERT_EQ(reverse, nullptr);
    reverse = bytes;
  }
  ASSERT_NE(reverse, nullptr);

  // Scope zero is a synthetic root. The next scope is the unrelated top
  // module, which is also a legal vpiInstance target kind.
  ASSERT_GT(header.getScopeCount(), 1u);
  uint32_t topTarget = 0;
  ASSERT_TRUE(tryPackTableIndex(TableKind::Scope, 1, topTarget));
  for (uint32_t wrongOwner : {otherTarget, topTarget}) {
    RelationWriter(reverse).setTargetIndexAndTable(wrongOwner);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
  }
}

TEST(GeneratedVPIStaticArrays, ValidatesPackedImmediateAssertionTiming) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  uint8_t *assertion = nullptr;
  for (uint64_t index = 0; index < header.getStatementCount(); ++index) {
    auto *bytes = image.bytes.data() + header.getStatementOffset() +
                  index * StatementLayout.size;
    StatementView statement(bytes);
    if (statement.getVPIKind() != vpiImmediateAssert)
      continue;
    assertion = bytes;
    break;
  }
  ASSERT_NE(assertion, nullptr);
  uint16_t flags = StatementView(assertion).getFlags();
  EXPECT_EQ(flags & statementAssertionTimingMask,
            statementAssertionTimingKnown | statementAssertionDeferred);
  flags &= ~statementAssertionTimingMask;
  StatementWriter(assertion).setFlags(flags | statementAssertionTimingKnown |
                                      statementAssertionFinal);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);

  // Legacy records have no timing metadata, even when their assertion was
  // deferred. A zero flag word must not report a simple-immediate mode.
  StatementWriter(assertion).setFlags(flags);
  image.seal();
  const auto legacy = image.reflectionExecution();
  VPIContext fixture;
  fixture.start(&legacy);
  ASSERT_NE(fixture.context, nullptr);
  vpiHandle items = vpi_iterate(vpiAssertion, nullptr);
  ASSERT_NE(items, nullptr);
  unsigned checked = 0;
  while (vpiHandle item = vpi_scan(items)) {
    if (vpi_get(vpiType, item) == vpiImmediateAssert) {
      EXPECT_EQ(vpi_get(vpiIsDeferred, item), vpiUndefined);
      EXPECT_EQ(vpi_get(vpiIsFinal, item), vpiUndefined);
      ++checked;
    }
    EXPECT_EQ(vpi_release_handle(item), 1);
  }
  EXPECT_EQ(checked, 1u);
}

TEST(GeneratedVPIStaticArrays, ValidatesPackedConcurrentAssertionProperties) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  uint8_t *assertion = nullptr;
  uint8_t *cover = nullptr;
  for (uint64_t index = 0; index < directory.getStaticObjectCount(); ++index) {
    uint8_t *bytes = image.bytes.data() + directory.getStaticObjectOffset() +
                     index * StaticObjectLayout.size;
    auto kind = StaticObjectView(bytes).getVPIKind();
    if (kind == vpiAssert)
      assertion = bytes;
    else if (kind == vpiCover)
      cover = bytes;
  }
  ASSERT_NE(assertion, nullptr);
  ASSERT_NE(cover, nullptr);
  EXPECT_EQ(StaticObjectView(assertion).getFlags(),
            assertionClockInferredBits.known);
  EXPECT_EQ(StaticObjectView(cover).getFlags(),
            concurrentAssertionPropertyMask);
  for (uint64_t index = 0; index < directory.getFixedPropertyCount(); ++index) {
    auto selector = FixedPropertyView(image.bytes.data() +
                                      directory.getFixedPropertyOffset() +
                                      index * FixedPropertyLayout.size)
                        .getSelector();
    EXPECT_FALSE(concurrentAssertionPropertyBits(selector).known);
  }

  constexpr uint8_t name[] = "top.check";
  talos_rt_design_cursor_v1 cursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(&image.execution, name, sizeof(name) - 1,
                                      &cursor),
            TALOS_RT_OK);
  talos_rt_design_info_v1 info{};
  ASSERT_EQ(talos_rt_v1_design_info(&image.execution, cursor, &info),
            TALOS_RT_OK);
  EXPECT_EQ(info.capabilities & concurrentAssertionPropertyMask, 0u);

  StaticObjectWriter(assertion).setFlags(assertionCoverSequenceBits.known);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
  StaticObjectWriter(assertion).setFlags(assertionClockInferredBits.known);
  for (uint16_t value :
       {assertionClockInferredBits.value, assertionCoverSequenceBits.value}) {
    StaticObjectWriter(cover).setFlags(value);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
  }

  // A legacy cover carries neither immutable fact.
  StaticObjectWriter(cover).setFlags(0);
  image.seal();
  const auto legacy = image.reflectionExecution();
  VPIContext fixture;
  fixture.start(&legacy);
  ASSERT_NE(fixture.context, nullptr);
  char scopeName[] = "top.conditional";
  vpiHandle scope = vpi_handle_by_name(scopeName, nullptr);
  ASSERT_NE(scope, nullptr);
  vpiHandle assertions = vpi_iterate(vpiAssertion, scope);
  ASSERT_NE(assertions, nullptr);
  unsigned checked = 0;
  while (vpiHandle handle = vpi_scan(assertions)) {
    if (vpi_get(vpiType, handle) == vpiCover) {
      EXPECT_EQ(vpi_get(vpiIsClockInferred, handle), vpiUndefined);
      EXPECT_EQ(vpi_get(vpiIsCoverSequence, handle), vpiUndefined);
      ++checked;
    }
    EXPECT_EQ(vpi_release_handle(handle), 1);
  }
  EXPECT_EQ(checked, 1u);
  EXPECT_EQ(vpi_release_handle(scope), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsAssertionEndLineWithoutColumn) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  SemanticDirectoryView directory(image.bytes.data() + header.getReserved());
  const uint64_t count = directory.getFixedPropertyCount();
  const uint64_t base = directory.getFixedPropertyOffset();
  bool removed = false;
  for (uint64_t index = 0; index + 1 < count; ++index) {
    uint64_t row = base + index * FixedPropertyLayout.size;
    FixedPropertyView line(image.bytes.data() + row);
    if (line.getSelector() != vpiEndLine)
      continue;
    uint64_t next = row + FixedPropertyLayout.size;
    FixedPropertyView column(image.bytes.data() + next);
    ASSERT_EQ(column.getSelector(), vpiEndColumn);
    ASSERT_EQ(column.getSourceIndexAndTable(), line.getSourceIndexAndTable());
    std::move(image.bytes.begin() + next + FixedPropertyLayout.size,
              image.bytes.begin() + base + count * FixedPropertyLayout.size,
              image.bytes.begin() + next);
    SemanticDirectoryWriter(image.bytes.data() + header.getReserved())
        .setFixedPropertyCount(count - 1);
    removed = true;
    break;
  }
  ASSERT_TRUE(removed);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, RejectsDuplicateDesignAssertion) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  HeaderView header(image.bytes.data());
  uint32_t first = UINT32_MAX;
  bool duplicated = false;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    auto *bytes = image.bytes.data() + header.getRelationOffset() +
                  index * RelationLayout.size;
    RelationView row(bytes);
    if (row.getSelector() != vpiAssertion ||
        unpackRelationSourceKind(row.getSourceKindAndTable()) != 0)
      continue;
    if (first == UINT32_MAX) {
      first = row.getTargetIndexAndTable();
      continue;
    }
    RelationWriter(bytes).setTargetIndexAndTable(first);
    duplicated = true;
    break;
  }
  ASSERT_TRUE(duplicated);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, RejectsMemoryOutsideItsGenerateScope) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  uint32_t moduleArray = UINT32_MAX;
  size_t generatedMemoryOffset = 0;
  for (size_t index = 0; index != get64(image.bytes, 168); ++index) {
    size_t offset = get64(image.bytes, 160) + index * RelationLayout.size;
    RelationView row(image.bytes.data() + offset);
    uint32_t ownerKind = unpackRelationSourceKind(row.getSourceKindAndTable());
    if (ownerKind == vpiModule && row.getSelector() == vpiRegArray)
      moduleArray = row.getTargetIndexAndTable();
    if (ownerKind == vpiGenScope && row.getSelector() == vpiMemory)
      generatedMemoryOffset = offset;
  }
  ASSERT_NE(moduleArray, UINT32_MAX);
  ASSERT_NE(generatedMemoryOffset, 0u);
  RelationWriter(image.bytes.data() + generatedMemoryOffset)
      .setTargetIndexAndTable(moduleArray);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, TraversesInstancesInsideGenerateScopes) {
  VPIContext fixture;
  fixture.start();

  char moduleName[] = "top";
  vpiHandle module = vpi_handle_by_name(moduleName, nullptr);
  ASSERT_NE(module, nullptr);
  for (const auto &[selector, expected] :
       {std::pair(vpiModule, "top.m[0][0]"),
        std::pair(vpiInterface, "top.i[2]"),
        std::pair(vpiProgram, "top.p[-2]")}) {
    auto names = scanNames(vpi_iterate(selector, module));
    EXPECT_NE(std::find(names.begin(), names.end(), expected), names.end());
    for (const auto &name : names) {
      EXPECT_NE(name.find("top.generated"), 0u);
      EXPECT_NE(name.find("top.conditional"), 0u);
    }
  }

  for (const char *name : {"top.generated[-3]", "top.conditional"}) {
    SCOPED_TRACE(name);
    vpiHandle generated = vpi_handle_by_name(const_cast<char *>(name), nullptr);
    ASSERT_NE(generated, nullptr);
    std::string childName = std::string(name) + ".child";
    std::vector<std::string> expected{childName};
    if (std::strcmp(name, "top.conditional") == 0) {
      expected.insert(expected.begin(), "top.conditional.cb");
      expected.emplace_back("top.conditional.ifc");
      expected.emplace_back("top.conditional.prog");
      EXPECT_EQ(scanNames(vpi_iterate(vpiClockingBlock, generated)),
                (std::vector<std::string>{"top.conditional.cb"}));
      EXPECT_EQ(scanNames(vpi_iterate(vpiInterface, generated)),
                (std::vector<std::string>{"top.conditional.ifc"}));
      EXPECT_EQ(scanNames(vpi_iterate(vpiProgram, generated)),
                (std::vector<std::string>{"top.conditional.prog"}));
    }
    auto internal = scanNames(vpi_iterate(vpiInternalScope, generated));
    std::sort(internal.begin(), internal.end());
    EXPECT_EQ(internal, expected);
    EXPECT_EQ(scanNames(vpi_iterate(vpiModule, generated)),
              (std::vector<std::string>{childName}));
    vpiHandle child = vpi_handle_by_name(childName.data(), nullptr);
    ASSERT_NE(child, nullptr);
    vpiHandle enclosing = vpi_handle(vpiModule, child);
    ASSERT_NE(enclosing, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, enclosing), "top");
    EXPECT_EQ(vpi_release_handle(enclosing), 1);
    EXPECT_EQ(vpi_release_handle(child), 1);
    EXPECT_EQ(vpi_release_handle(generated), 1);
  }

  char generatedName[] = "top.generated[-3]";
  vpiHandle generated = vpi_handle_by_name(generatedName, nullptr);
  ASSERT_NE(generated, nullptr);
  vpiHandle arrays = vpi_iterate(vpiModuleArray, generated);
  ASSERT_NE(arrays, nullptr);
  vpiHandle array = vpi_scan(arrays);
  ASSERT_NE(array, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, array), "top.generated[-3].workers");
  EXPECT_EQ(vpi_scan(arrays), nullptr);
  EXPECT_EQ(scanNames(vpi_iterate(vpiModule, array)),
            (std::vector<std::string>{"top.generated[-3].workers[0]",
                                      "top.generated[-3].workers[1]"}));
  vpiHandle member = vpi_handle_by_index(array, 1);
  ASSERT_NE(member, nullptr);
  EXPECT_EQ(vpi_compare_objects(vpi_handle(vpiModule, member), module), 1);
}

TEST(GeneratedVPIStaticArrays, RejectsGeneratedChildInAnotherEnclosingScope) {
  using namespace talos::reflection;
  for (TableKind sourceTable : {TableKind::Object, TableKind::StaticObject}) {
    SCOPED_TRACE(static_cast<unsigned>(sourceTable));
    MutableStaticArraysImage image;
    ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
    size_t relations = get64(image.bytes, 160);
    size_t count = get64(image.bytes, 168);
    bool corrupted = false;
    for (size_t index = 0; index != count; ++index) {
      size_t relation = relations + index * RelationLayout.size;
      uint16_t source = get16(image.bytes, relation + 14);
      if (unpackRelationSourceTable(source) != sourceTable ||
          unpackRelationSourceKind(source) != vpiGenScope ||
          get16(image.bytes, relation + 12) != vpiInternalScope ||
          unpackTableIndexKind(get32(image.bytes, relation + 4)) !=
              TableKind::Scope)
        continue;
      // "top" is a legal module target, but its physical parent is $root,
      // whereas this generate scope belongs to top.
      put32(image.bytes, relation + 4, 1);
      corrupted = true;
      break;
    }
    ASSERT_TRUE(corrupted);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
  }
}

TEST(GeneratedVPIStaticArrays, RejectsGenerateArrayInAnotherEnclosingScope) {
  using namespace talos::reflection;
  MutableStaticArraysImage image;
  ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
  size_t relations = get64(image.bytes, 160);
  size_t count = get64(image.bytes, 168);
  size_t moduleRelation = 0;
  uint32_t interfaceArray = 0;
  for (size_t index = 0; index != count; ++index) {
    size_t relation = relations + index * RelationLayout.size;
    if (get16(image.bytes, relation + 12) != vpiGenScopeArray)
      continue;
    uint16_t source = get16(image.bytes, relation + 14);
    if (unpackRelationSourceKind(source) == vpiModule)
      moduleRelation = relation;
    if (unpackRelationSourceKind(source) == vpiInterface)
      interfaceArray = get32(image.bytes, relation + 4);
  }
  ASSERT_NE(moduleRelation, 0u);
  ASSERT_NE(interfaceArray, 0u);
  // This is a valid array identity, but it belongs to the interface.
  put32(image.bytes, moduleRelation + 4, interfaceArray);
  image.seal();
  EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
            TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedVPIStaticArrays, RejectsCorruptRelationIndexImage) {
  using namespace talos::reflection;
  constexpr uint32_t objectTableTag = uint32_t{1} << 30;

  // Sparse generate lookup has separate source-ordinal and sorted-key slices.
  // Both are required to describe the same bijection.
  {
    MutableStaticArraysImage image;
    ASSERT_EQ(talos_rt_v1_design_validate(&image.execution), TALOS_RT_OK);
    size_t directory = get32(image.bytes, 12);
    size_t indices = get64(image.bytes, directory + 48);
    size_t indexCount = get64(image.bytes, directory + 56);
    size_t keys = get64(image.bytes, directory + 80);
    bool corrupted = false;
    for (size_t index = 0; index != indexCount; ++index) {
      size_t record = indices + index * RelationIndexLayout.size;
      if (get16(image.bytes, record + 10) != 1)
        continue;
      uint32_t firstOrdinalKey = get32(image.bytes, record + 16);
      put64(image.bytes,
            keys + size_t{firstOrdinalKey} * RelationIndexKeyLayout.size,
            UINT64_C(0x5a5a5a5a));
      corrupted = true;
      break;
    }
    ASSERT_TRUE(corrupted);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
  }

  // A reverse vpiPrimitiveArray edge may target another legal primitive-array
  // kind. It must nevertheless point to the exact canonical indexed container.
  {
    MutableStaticArraysImage image;
    size_t directory = get32(image.bytes, 12);
    size_t indices = get64(image.bytes, directory + 48);
    size_t indexCount = get64(image.bytes, directory + 56);
    size_t members = get64(image.bytes, directory + 96);
    size_t memberCount = get64(image.bytes, directory + 104);
    size_t objects = get64(image.bytes, 64);
    size_t objectCount = get64(image.bytes, 72);
    size_t relations = get64(image.bytes, 160);
    size_t relationCount = get64(image.bytes, 168);
    uint32_t switchArray = UINT32_MAX;
    for (uint32_t index = 0; index != objectCount; ++index)
      if (get32(image.bytes, objects + size_t{index} * 96) >> 16 ==
          vpiSwitchArray) {
        switchArray = index;
        break;
      }
    ASSERT_NE(switchArray, UINT32_MAX);

    bool corrupted = false;
    for (size_t memberIndex = 0; memberIndex != memberCount; ++memberIndex) {
      size_t member = members + memberIndex * RelationIndexMemberLayout.size;
      uint32_t packedMember = get32(image.bytes, member);
      uint32_t memberTable = packedMember >> 30;
      uint32_t memberObject = packedMember & UINT32_C(0x3fffffff);
      if (memberTable != 1 ||
          get32(image.bytes, objects + size_t{memberObject} * 96) >> 16 !=
              vpiGate)
        continue;
      uint32_t relationIndex = get32(image.bytes, member + 4);
      ASSERT_LT(relationIndex, indexCount);
      uint32_t arrayObject =
          get32(image.bytes,
                indices + size_t{relationIndex} * RelationIndexLayout.size);
      ASSERT_EQ(get32(image.bytes, objects + size_t{arrayObject} * 96) >> 16,
                vpiGateArray);
      for (size_t relationIndex = 0; relationIndex != relationCount;
           ++relationIndex) {
        size_t relation = relations + relationIndex * RelationLayout.size;
        uint16_t source = get16(image.bytes, relation + 14);
        if (get32(image.bytes, relation) == memberObject &&
            (source >> 14) == memberTable &&
            (source & (uint16_t{1} << 13)) == 0 &&
            get32(image.bytes, relation + 4) ==
                (objectTableTag | arrayObject)) {
          put32(image.bytes, relation + 4, objectTableTag | switchArray);
          corrupted = true;
          break;
        }
      }
      if (corrupted)
        break;
    }
    ASSERT_TRUE(corrupted);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
  }

  // Primitive input count and its derived scalar range are one checked unit.
  {
    MutableStaticArraysImage image;
    size_t objects = get64(image.bytes, 64);
    size_t objectCount = get64(image.bytes, 72);
    bool corrupted = false;
    for (size_t index = 0; index != objectCount; ++index) {
      size_t object = objects + index * 96;
      if (get32(image.bytes, object) >> 16 != vpiUdp ||
          get64(image.bytes, object + 56) == 0)
        continue;
      put64(image.bytes, object + 64, get64(image.bytes, object + 64) + 1);
      corrupted = true;
      break;
    }
    ASSERT_TRUE(corrupted);
    image.seal();
    EXPECT_EQ(talos_rt_v1_design_validate(&image.execution),
              TALOS_RT_INVALID_DESIGN);
  }
}

} // namespace
