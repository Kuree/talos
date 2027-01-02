//===- GeneratedVPICallSitesTest.cpp - Exact source call identity ---------===//

#include "../lib/RuntimeInternal.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/DialectRegistry.h"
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
#include <cstdlib>
#include <string>
#include <vector>

namespace {
using namespace talos::reflection;

template <typename Bytes> uint64_t imageChecksum(const Bytes &bytes) {
  uint64_t hash = talos_stable_image_checksum(bytes.data(), bytes.size(), 32);
  return hash;
}

TEST(GeneratedDesignDatabase, CallSites) {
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
  uint64_t checksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    checksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             checksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  HeaderView header(encoded->designDatabase.data());
  SemanticDirectoryView directory(encoded->designDatabase.data() +
                                  header.getReserved());
  ASSERT_EQ(directory.getCallSiteBindingCount(), 4u);
  const uint64_t first = directory.getCallSiteBindingOffset();
  talos_rt_design_cursor_v1 calls[4]{};
  for (uint64_t index = 0; index != 4; ++index) {
    uint64_t owner = 0;
    bool statement = false;
    ASSERT_EQ(talos_rt_cached_vpi_call(runtime, 20 + index, &calls[index],
                                       &owner, &statement),
              TALOS_RT_OK);
    EXPECT_EQ(owner, index == 0 ? 44u : 45u);
    EXPECT_EQ(statement, index == 0);
    CallSiteBindingView row(encoded->designDatabase.data() + first +
                            index * CallSiteBindingLayout.size);
    EXPECT_EQ(row.getID(), 20u + index);
    EXPECT_EQ(row.getFlags(), index == 3 ? 1u : 0u);
  }
  uint64_t owner = 0;
  bool statement = false;
  talos_rt_design_cursor_v1 selected{};
  ASSERT_EQ(talos_rt_cached_vpi_statement(runtime, 11, &selected, &owner),
            TALOS_RT_OK);
  EXPECT_EQ(selected.offset, calls[0].offset);
  EXPECT_EQ(owner, 44u);
  EXPECT_EQ(talos_rt_cached_vpi_call_target(runtime, 20, 45), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_cached_vpi_call_target(runtime, 20, 46), TALOS_RT_EOF);
  EXPECT_EQ(talos_rt_cached_vpi_call_target(runtime, 21, 46), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_cached_vpi_call_target(runtime, 23, 46), TALOS_RT_EOF);
  EXPECT_EQ(talos_rt_cached_vpi_call_target(runtime, 22, 46), TALOS_RT_EOF);
  EXPECT_EQ(talos_rt_cached_vpi_call_target(runtime, 999, 46), TALOS_RT_EOF);
  EXPECT_EQ(
      talos_rt_cached_vpi_frame_origin(runtime, 1, 21, &selected, &statement),
      TALOS_RT_OK);
  EXPECT_EQ(selected.offset, calls[1].offset);
  EXPECT_FALSE(statement);
  EXPECT_EQ(
      talos_rt_cached_vpi_frame_origin(runtime, 1, 22, &selected, &statement),
      TALOS_RT_EOF);
  EXPECT_EQ(selected.offset, 0u);
  EXPECT_EQ(
      talos_rt_cached_vpi_frame_origin(runtime, 2, 13, &selected, &statement),
      TALOS_RT_EOF);
  ASSERT_EQ(
      talos_rt_cached_vpi_frame_origin(runtime, 2, 12, &selected, &statement),
      TALOS_RT_OK);
  EXPECT_TRUE(statement);
  auto namedBlock = selected;
  ASSERT_EQ(talos_rt_cached_vpi_code_unit_scope(runtime, 47, &selected, &owner),
            TALOS_RT_OK);
  EXPECT_EQ(selected.offset, namedBlock.offset);
  EXPECT_EQ(owner, 45u);
  ASSERT_EQ(
      talos_rt_cached_vpi_frame_origin(runtime, 0, 47, &selected, &statement),
      TALOS_RT_OK);
  EXPECT_TRUE(statement);
  EXPECT_EQ(selected.offset, namedBlock.offset);
  VPIRelationRange range{};
  ASSERT_EQ(talos_rt_cached_vpi_relation_range(runtime, calls[1], vpiScope,
                                               false, &range),
            TALOS_RT_OK);
  ASSERT_EQ(range.count, 1u);
  uint32_t kind = 0;
  ASSERT_EQ(talos_rt_cached_vpi_relation_target(runtime, range.first, &selected,
                                                &kind, &statement),
            TALOS_RT_OK);
  EXPECT_EQ(selected.offset, namedBlock.offset);
  EXPECT_TRUE(statement);
  VPIFixedPropertyValue name{};
  ASSERT_EQ(
      talos_rt_cached_vpi_fixed_property(runtime, calls[0], vpiName, &name),
      TALOS_RT_OK);
  EXPECT_EQ(std::string(reinterpret_cast<const char *>(name.stringData),
                        name.stringSize),
            "worker.with.dot");
  ASSERT_EQ(
      talos_rt_cached_vpi_fixed_property(runtime, calls[2], vpiName, &name),
      TALOS_RT_OK);
  EXPECT_EQ(std::string(reinterpret_cast<const char *>(name.stringData),
                        name.stringSize),
            "$system.with.dot");
  EXPECT_EQ(
      talos_rt_cached_vpi_fixed_property(runtime, calls[1], vpiName, &name),
      TALOS_RT_EOF);
  EXPECT_EQ(
      talos_rt_cached_vpi_call(runtime, 999, &selected, &owner, &statement),
      TALOS_RT_EOF);
  EXPECT_EQ(selected.offset, 0u);
  EXPECT_EQ(owner, 0u);
  EXPECT_EQ(talos_rt_cached_vpi_call(runtime, 20, nullptr, &owner, &statement),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(
      talos_rt_cached_vpi_call(nullptr, 20, &selected, &owner, &statement),
      TALOS_RT_INVALID_HANDLE);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  auto initial = vpi_handle_by_name(const_cast<char *>("top.initial"), nullptr);
  ASSERT_NE(initial, nullptr);
  auto taskCall = vpi_handle(vpiStmt, initial);
  ASSERT_NE(taskCall, nullptr);
  EXPECT_EQ(vpi_get(vpiType, taskCall), vpiTaskCall);
  EXPECT_STREQ(vpi_get_str(vpiName, taskCall), "worker.with.dot");
  auto target = vpi_handle(vpiTask, taskCall);
  ASSERT_NE(target, nullptr);
  auto declared = vpi_handle_by_name(const_cast<char *>("top.worker"), nullptr);
  ASSERT_NE(declared, nullptr);
  EXPECT_EQ(vpi_compare_objects(target, declared), 1);
  EXPECT_EQ(vpi_release_handle(declared), 1);
  EXPECT_EQ(vpi_release_handle(target), 1);
  EXPECT_EQ(vpi_release_handle(taskCall), 1);
  EXPECT_EQ(vpi_release_handle(initial), 1);
  talos_rt_v1_context_destroy(runtime);

  auto invalid = [&](auto mutate) {
    auto bytes = encoded->designDatabase;
    mutate(bytes);
    HeaderWriter(bytes.data()).setChecksum(imageChecksum(bytes));
    auto corrupt = execution;
    corrupt.design_database = bytes.data();
    corrupt.design_database_size = bytes.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  };
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + first).setID(0);
  });
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + first).setID(UINT64_C(1) << 63);
  });
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + first)
        .setOwnerCodeUnitIndex(UINT32_MAX);
  });
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + first)
        .setObjectIndexAndTable(UINT32_MAX);
  });
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + first).setFlags(2);
  });
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + first).setReserved(1);
  });
  invalid([&](auto &bytes) {
    CallSiteBindingView firstRow(bytes.data() + first);
    CallSiteBindingWriter(bytes.data() + first + CallSiteBindingLayout.size)
        .setObjectIndexAndTable(firstRow.getObjectIndexAndTable());
  });
  invalid([&](auto &bytes) {
    CallSiteBindingView nested(bytes.data() + first +
                               CallSiteBindingLayout.size);
    CallSiteBindingWriter(bytes.data() + first)
        .setOwnerCodeUnitIndex(nested.getOwnerCodeUnitIndex());
  });
  // Physical scope alone cannot justify a different lexical call owner.
  invalid([&](auto &bytes) {
    CallSiteBindingView initialOwner(bytes.data() + first);
    CallSiteBindingWriter(bytes.data() + first + CallSiteBindingLayout.size)
        .setOwnerCodeUnitIndex(initialOwner.getOwnerCodeUnitIndex());
  });
  invalid([&](auto &bytes) {
    SemanticDirectoryWriter(bytes.data() + header.getReserved())
        .setCallSiteBindingCount(3);
  });
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + first + 2 * CallSiteBindingLayout.size)
        .setFlags(1);
  });
}
// IEEE 1800-2023 36.9.1: each user-defined system task call site keeps a dense
// slot that binds to its registration when compilation ends (36.10.2).
TEST(GeneratedDesignDatabase, UserSystemTaskSlots) {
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
  uint64_t checksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    checksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             checksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);

  // A user call site row carries its slot in the reserved word; the built-in
  // $display row carries neither the flag nor a slot.
  HeaderView header(encoded->designDatabase.data());
  SemanticDirectoryView directory(encoded->designDatabase.data() +
                                  header.getReserved());
  ASSERT_EQ(directory.getCallSiteBindingCount(), 4u);
  std::vector<uint64_t> userRows;
  for (uint64_t index = 0; index != 4; ++index) {
    uint64_t offset = directory.getCallSiteBindingOffset() +
                      index * CallSiteBindingLayout.size;
    CallSiteBindingView row(encoded->designDatabase.data() + offset);
    if (row.getFlags() & callSiteUserSystemTask) {
      EXPECT_EQ(row.getReserved(), userRows.size());
      userRows.push_back(offset);
    } else {
      EXPECT_EQ(row.getID(), 21u);
      EXPECT_EQ(row.getReserved(), 0u);
    }
  }
  ASSERT_EQ(userRows.size(), 3u);

  auto invalid = [&](auto mutate) {
    auto bytes = encoded->designDatabase;
    mutate(bytes);
    HeaderWriter(bytes.data()).setChecksum(imageChecksum(bytes));
    auto corrupt = execution;
    corrupt.design_database = bytes.data();
    corrupt.design_database_size = bytes.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  };
  // A repeated or skipped slot would leave a registration unbound.
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + userRows.back()).setReserved(0);
  });
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + userRows.back()).setReserved(3);
  });
  // A built-in call has no slot.
  invalid([&](auto &bytes) {
    CallSiteBindingWriter(bytes.data() + directory.getCallSiteBindingOffset() +
                          CallSiteBindingLayout.size)
        .setReserved(1);
  });

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  struct Counts {
    unsigned compiled = 0, executed = 0;
  } counts;
  auto observe = [](PLI_BYTE8 *data) -> PLI_INT32 {
    auto &probe = *reinterpret_cast<Counts *>(data);
    vpiHandle call = vpi_handle(vpiSysTfCall, nullptr);
    EXPECT_NE(call, nullptr);
    if (!call)
      return 0;
    // 37.42 details 3 and 5.
    EXPECT_EQ(vpi_get(vpiType, call), vpiSysTaskCall);
    EXPECT_EQ(vpi_get(vpiUserDefn, call), 1);
    vpiHandle registration = vpi_handle(vpiUserSystf, call);
    EXPECT_NE(registration, nullptr);
    if (registration)
      vpi_release_handle(registration);
    // 38.33, 38.14: a call keeps its own user data across executions.
    if (!vpi_get_userdata(call)) {
      EXPECT_EQ(vpi_put_userdata(call, &probe), 1);
      ++probe.compiled;
    } else {
      EXPECT_EQ(vpi_get_userdata(call), &probe);
      ++probe.executed;
    }
    vpi_release_handle(call);
    return 0;
  };
  char names[][16] = {"$probe", "$finish_now"};
  for (auto &name : names) {
    s_vpi_systf_data registration{};
    registration.type = vpiSysTask;
    registration.tfname = name;
    registration.compiletf = observe;
    registration.calltf = observe;
    registration.user_data = reinterpret_cast<PLI_BYTE8 *>(&counts);
    ASSERT_NE(vpi_register_systf(&registration), nullptr);
  }
  // No slot is bound before compilation ends (36.10.2).
  EXPECT_EQ(talos_rt_v1_vpi_user_system_task(runtime, 0),
            TALOS_RT_INVALID_DESIGN);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  EXPECT_EQ(counts.compiled, 3u);
  EXPECT_EQ(counts.executed, 0u);
  // A bound slot runs only while the simulation runs (36.8.3).
  EXPECT_EQ(talos_rt_v1_vpi_user_system_task(runtime, 0),
            TALOS_RT_INVALID_LIFECYCLE);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  for (uint32_t slot : {0u, 1u, 1u, 2u})
    EXPECT_EQ(talos_rt_v1_vpi_user_system_task(runtime, slot), TALOS_RT_OK);
  EXPECT_EQ(counts.compiled, 3u);
  EXPECT_EQ(counts.executed, 4u);
  EXPECT_EQ(talos_rt_v1_vpi_user_system_task(runtime, 3),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(vpi_handle(vpiSysTfCall, nullptr), nullptr);
  EXPECT_EQ(talos_rt_v1_vpi_end_simulation(runtime), TALOS_RT_OK);
  talos_rt_v1_context_destroy(runtime);
}
} // namespace
