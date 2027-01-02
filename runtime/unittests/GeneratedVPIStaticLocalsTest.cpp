//===- GeneratedVPIStaticLocalsTest.cpp - Procedural static scopes -------===//
#include "../lib/RuntimeInternal.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Parser/Parser.h"
#include "talos/Conversion/SimulationToBytecode.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Runtime/StableHash.h"

// After the MLIR headers: vpi_user.h defines macros such as vpiType.
#include "sv_vpi_user.h"
#include "vpi_user.h"
#include "gtest/gtest.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <string>
#include <tuple>
#include <vector>
namespace {
// Encodes TALOS_TEST_INPUT under --vpi=full and describes it to the runtime.
struct EncodedInput {
  talos::EncodedSimulationDesign design;
  talos_rt_execution_descriptor_v1 execution{};
};
void encodeInput(EncodedInput &result) {
  const char *input = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(input, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(input, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  result.design = std::move(*encoded);
  auto &execution = result.execution;
  execution.version = TALOS_RT_VERSION;
  execution.flags = result.design.executionFlags;
  execution.bytecode = result.design.bytecode.data();
  execution.bytecode_size = result.design.bytecode.size();
  execution.design_database = result.design.designDatabase.data();
  execution.design_database_size = result.design.designDatabase.size();
  execution.state_bit_count = result.design.stateBitCount;
  for (unsigned byte = 0; byte != 8; ++byte)
    execution.checksum |= uint64_t{result.design.bytecode[32 + byte]}
                          << (byte * 8);
}
void checkStaticLocals(bool sourceTypes) {
  EncodedInput loaded;
  ASSERT_NO_FATAL_FAILURE(encodeInput(loaded));
  auto *encoded = &loaded.design;
  auto &execution = loaded.execution;
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  std::vector<vpiHandle> handles;
  auto keep = [&](vpiHandle handle) {
    if (handle)
      handles.push_back(handle);
    return handle;
  };
  auto children = [&](vpiHandle parent, int selector) {
    std::vector<vpiHandle> result;
    auto iterator = vpi_iterate(selector, parent);
    if (!iterator)
      return result;
    auto use = keep(vpi_handle(vpiUse, iterator));
    EXPECT_EQ(vpi_compare_objects(use, parent), 1);
    while (auto child = vpi_scan(iterator))
      result.push_back(keep(child));
    return result;
  };
  auto function =
      keep(vpi_handle_by_name(const_cast<char *>("top.work"), nullptr));
  ASSERT_NE(function, nullptr);
  EXPECT_EQ(vpi_get(vpiType, function), vpiFunction);
  auto outer = keep(vpi_handle(vpiStmt, function));
  ASSERT_NE(outer, nullptr);

  if (sourceTypes) {
    EXPECT_EQ(vpi_get(vpiType, outer), vpiBegin);
    auto nested = children(outer, vpiStmt);
    ASSERT_EQ(nested.size(), 1u);
    auto inner = nested[0];
    auto outerValues = children(outer, vpiVariables);
    auto innerValues = children(inner, vpiVariables);
    ASSERT_EQ(outerValues.size(), 1u);
    ASSERT_EQ(innerValues.size(), 2u);
    auto outerAliases = children(outer, vpiTypedef);
    auto innerAliases = children(inner, vpiTypedef);
    ASSERT_EQ(outerAliases.size(), 1u);
    ASSERT_EQ(innerAliases.size(), 1u);
    const char *names[] = {"state", "value", "anonymous"};
    std::vector<vpiHandle> values{outerValues[0], innerValues[0],
                                  innerValues[1]};
    for (size_t index = 0; index != values.size(); ++index) {
      EXPECT_STREQ(vpi_get_str(vpiName, values[index]), names[index]);
      EXPECT_EQ(vpi_get(vpiAutomatic, values[index]), 0);
      EXPECT_EQ(vpi_compare_objects(keep(vpi_handle(vpiScope, values[index])),
                                    index ? inner : outer),
                1);
      auto type = keep(vpi_handle(vpiTypespec, values[index]));
      ASSERT_NE(type, nullptr);
      EXPECT_EQ(vpi_get(vpiType, type),
                index == 1 ? vpiIntTypespec : vpiEnumTypespec);
      if (index < 2)
        EXPECT_EQ(vpi_compare_objects(type, index ? innerAliases[0]
                                                  : outerAliases[0]),
                  1);
      else {
        auto constants = children(type, vpiEnumConst);
        ASSERT_EQ(constants.size(), 1u);
        EXPECT_STREQ(vpi_get_str(vpiName, constants[0]), "B");
      }
    }
  } else {
    auto values = children(function, vpiVariables);
    ASSERT_EQ(values.size(), 3u);
    const char *names[] = {"first", "b.dot", "last"};
    for (size_t index = 0; index != values.size(); ++index) {
      EXPECT_STREQ(vpi_get_str(vpiName, values[index]), names[index]);
      EXPECT_EQ(vpi_get(vpiAutomatic, values[index]), index != 1);
      EXPECT_EQ(vpi_compare_objects(keep(vpi_handle(vpiScope, values[index])),
                                    function),
                1);
    }
    auto blockValues = children(outer, vpiVariables);
    ASSERT_EQ(blockValues.size(), 1u);
    EXPECT_STREQ(vpi_get_str(vpiName, blockValues[0]), "x");
    EXPECT_EQ(
        vpi_compare_objects(keep(vpi_handle(vpiScope, blockValues[0])), outer),
        1);
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(values[1], &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.value.integer, 0);

    talos_rt_design_cursor_v1 call{}, scope{}, statement{}, source{};
    uint64_t owner = 0;
    bool isStatement = false;
    ASSERT_EQ(talos_rt_cached_vpi_call(raw, 20, &call, &owner, &isStatement),
              TALOS_RT_OK);
    EXPECT_EQ(owner, 46u);
    ASSERT_EQ(talos_rt_cached_vpi_statement(raw, 11, &statement, &owner),
              TALOS_RT_OK);
    VPIRelationRange range{};
    ASSERT_EQ(
        talos_rt_cached_vpi_relation_range(raw, call, vpiScope, false, &range),
        TALOS_RT_OK);
    ASSERT_EQ(range.count, 1u);
    uint32_t kind = 0;
    ASSERT_EQ(talos_rt_cached_vpi_relation_target(raw, range.first, &scope,
                                                  &kind, &isStatement),
              TALOS_RT_OK);
    EXPECT_TRUE(isStatement);
    EXPECT_EQ(scope.offset, statement.offset);
    ASSERT_EQ(talos_rt_cached_vpi_initializer(raw, 46, &source), TALOS_RT_OK);
    talos_rt_design_cursor_v1 expected{};
    const std::string name = "top.work.block.x";
    ASSERT_EQ(talos_rt_v1_design_lookup(
                  &execution, reinterpret_cast<const uint8_t *>(name.data()),
                  name.size(), &expected),
              TALOS_RT_OK);
    EXPECT_EQ(source.offset, expected.offset);

    using namespace talos::reflection;
    const auto &image = encoded->designDatabase;
    HeaderView header(image.data());
    auto rejects = [&](auto mutate) {
      std::vector<uint8_t> bytes(image.begin(), image.end());
      mutate(bytes);
      uint64_t hash = talos_stable_image_checksum(bytes.data(), bytes.size(),
                                                  field::HeaderChecksum);
      HeaderWriter(bytes.data()).setChecksum(hash);
      auto invalid = execution;
      invalid.design_database = bytes.data();
      EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
    };
    rejects([&](auto &bytes) {
      ObjectWriter(bytes.data() + source.offset)
          .setCaps(ObjectView(bytes.data() + source.offset).getCaps() &
                   ~TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR);
    });
    uint32_t packed = 0;
    ASSERT_TRUE(tryPackTableIndex(TableKind::Object,
                                  (source.offset - header.getObjectOffset()) /
                                      ObjectLayout.size,
                                  packed));
    uint64_t reverse = 0;
    for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
      uint64_t offset = header.getRelationOffset() + i * RelationLayout.size;
      RelationView row(image.data() + offset);
      uint32_t endpoint = 0;
      ASSERT_TRUE(tryPackTableIndex(
          unpackRelationSourceTable(row.getSourceKindAndTable()),
          row.getSourceIndex(), endpoint));
      if (endpoint == packed && row.getSelector() == vpiScope &&
          !relationSourceIsIterate(row.getSourceKindAndTable()))
        reverse = offset;
    }
    ASSERT_NE(reverse, 0u);
    rejects([&](auto &bytes) {
      uint32_t module = 0;
      EXPECT_TRUE(tryPackTableIndex(TableKind::Scope, 1, module));
      RelationWriter(bytes.data() + reverse).setTargetIndexAndTable(module);
    });
  }
  for (auto handle : handles)
    EXPECT_EQ(vpi_release_handle(handle), 1);
}
TEST(GeneratedDesignDatabase, StaticLocalScopes) { checkStaticLocals(false); }
TEST(GeneratedDesignDatabase, StaticProceduralTypes) {
  checkStaticLocals(true);
}

// IEEE 1800-2023 6.21 and 9.3.4: the items of an unnamed block cannot be
// referenced hierarchically. They are reached only through their block.
TEST(GeneratedDesignDatabase, UnnamedBlockItems) {
  EncodedInput loaded;
  ASSERT_NO_FATAL_FAILURE(encodeInput(loaded));
  auto *encoded = &loaded.design;
  auto &execution = loaded.execution;
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  std::vector<vpiHandle> handles;
  auto keep = [&](vpiHandle handle) {
    if (handle)
      handles.push_back(handle);
    return handle;
  };
  auto named = [&](const char *name) {
    return keep(vpi_handle_by_name(const_cast<char *>(name), nullptr));
  };

  // The name top.x belongs to the module variable; top.y has no named item.
  auto top = named("top");
  auto moduleX = named("top.x");
  auto namedW = named("top.nb.w");
  ASSERT_NE(top, nullptr);
  ASSERT_NE(moduleX, nullptr);
  ASSERT_NE(namedW, nullptr);
  EXPECT_EQ(vpi_compare_objects(keep(vpi_handle(vpiScope, moduleX)), top), 1);
  EXPECT_EQ(named("top.y"), nullptr);

  // Each block reaches its own item.
  std::vector<std::pair<int, vpiHandle>> items;
  auto processes = vpi_iterate(vpiProcess, top);
  ASSERT_NE(processes, nullptr);
  while (auto process = vpi_scan(processes)) {
    auto block = keep(vpi_handle(vpiStmt, keep(process)));
    ASSERT_NE(block, nullptr);
    auto variables = vpi_iterate(vpiVariables, block);
    ASSERT_NE(variables, nullptr);
    while (auto variable = vpi_scan(variables)) {
      keep(variable);
      EXPECT_EQ(
          vpi_compare_objects(keep(vpi_handle(vpiScope, variable)), block), 1);
      items.push_back({vpi_get(vpiType, block), variable});
    }
  }
  ASSERT_EQ(items.size(), 3u);
  std::sort(items.begin(), items.end(),
            [](const auto &left, const auto &right) {
              return left.first < right.first;
            });
  EXPECT_EQ(items[0].first, vpiBegin);
  EXPECT_STREQ(vpi_get_str(vpiFullName, items[0].second), "top.x");
  EXPECT_EQ(vpi_compare_objects(items[0].second, moduleX), 0);
  EXPECT_EQ(items[1].first, vpiFork);
  EXPECT_STREQ(vpi_get_str(vpiFullName, items[1].second), "top.y");
  EXPECT_EQ(items[2].first, vpiNamedBegin);
  EXPECT_EQ(vpi_compare_objects(items[2].second, namedW), 1);

  // The validator rejects an indexed item whose vpiScope is an unnamed begin
  // or fork. It accepts an unindexed one only when its vpiScope is such a
  // block or another record has its name.
  using namespace talos::reflection;
  talos_rt_design_cursor_v1 unnamed{}, fork{}, block{};
  uint64_t owner = 0;
  ASSERT_EQ(talos_rt_cached_vpi_statement(raw, 11, &unnamed, &owner),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_cached_vpi_statement(raw, 12, &fork, &owner), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_cached_vpi_statement(raw, 13, &block, &owner),
            TALOS_RT_OK);
  const auto &image = encoded->designDatabase;
  HeaderView header(image.data());
  auto validate = [&](auto mutate) {
    std::vector<uint8_t> bytes(image.begin(), image.end());
    mutate(bytes);
    uint64_t hash = talos_stable_image_checksum(bytes.data(), bytes.size(),
                                                field::HeaderChecksum);
    HeaderWriter(bytes.data()).setChecksum(hash);
    auto changed = execution;
    changed.design_database = bytes.data();
    return talos_rt_v1_design_validate(&changed);
  };
  // Relations carry their source kind, so a block changes kind with them.
  auto setBlockKind = [&](std::vector<uint8_t> &bytes, uint64_t offset,
                          uint16_t kind, uint32_t name) {
    StatementWriter(bytes.data() + offset).setVPIKind(kind);
    StatementWriter(bytes.data() + offset).setName(name);
    uint64_t statement =
        (offset - header.getStatementOffset()) / StatementLayout.size;
    for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
      uint8_t *row =
          bytes.data() + header.getRelationOffset() + i * RelationLayout.size;
      uint16_t source = RelationView(row).getSourceKindAndTable();
      uint16_t packed = 0;
      if (unpackRelationSourceTable(source) == TableKind::Statement &&
          RelationView(row).getSourceIndex() == statement) {
        ASSERT_TRUE(tryPackRelationSource(TableKind::Statement, kind,
                                          relationSourceIsIterate(source),
                                          packed));
        RelationWriter(row).setSourceKindAndTable(packed);
      }
    }
  };
  uint32_t blockName = StatementView(image.data() + block.offset).getName();
  // Rewriting a block with its own kind and name keeps the image valid.
  EXPECT_EQ(validate([&](auto &bytes) {
              setBlockKind(bytes, block.offset, vpiNamedBegin, blockName);
            }),
            TALOS_RT_OK);
  // Naming the unnamed fork leaves its item top.y unindexed under a name that
  // no other record has.
  EXPECT_EQ(validate([&](auto &bytes) {
              setBlockKind(bytes, fork.offset, vpiNamedFork, blockName);
            }),
            TALOS_RT_INVALID_DESIGN);
  // Naming the unnamed begin leaves its item unindexed, but the module
  // variable has the name top.x.
  EXPECT_EQ(validate([&](auto &bytes) {
              setBlockKind(bytes, unnamed.offset, vpiNamedBegin, blockName);
            }),
            TALOS_RT_OK);
  // Unnaming the named begin leaves its item indexed.
  EXPECT_EQ(validate([&](auto &bytes) {
              setBlockKind(bytes, block.offset, vpiBegin, 0);
            }),
            TALOS_RT_INVALID_DESIGN);
  for (auto handle : handles)
    EXPECT_EQ(vpi_release_handle(handle), 1);
}
} // namespace
