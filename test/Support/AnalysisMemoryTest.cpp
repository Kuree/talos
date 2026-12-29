//===- AnalysisMemoryTest.cpp - Memory of the dense analyses --------------===//
//
// The dense analyses keep one state for each operation or loop iteration. The
// memory for these states must grow with the size of the body, not with its
// square, when many locations are live through the whole body.
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/SSAValueAnalysis.h"
#include "talos/Analysis/SourceMemoryAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Pass/PassManager.h"

#include "llvm/ADT/DenseMap.h"

#include "gtest/gtest.h"

#include <atomic>
#include <cstdlib>
#include <new>
#include <string>

using namespace mlir;

namespace {
std::atomic<uint64_t> allocated{0};
} // namespace

// Count every allocation of this program. The usual array and nothrow forms
// call these.
void *operator new(std::size_t size) {
  allocated += size;
  if (void *memory = std::malloc(size ? size : 1))
    return memory;
  std::abort();
}
void *operator new(std::size_t size, std::align_val_t alignment) {
  allocated += size;
#ifdef _WIN32
  void *memory = _aligned_malloc(size, std::size_t(alignment));
#else
  std::size_t align = std::size_t(alignment);
  void *memory = std::aligned_alloc(align, (size + align - 1) / align * align);
#endif
  if (!memory)
    std::abort();
  return memory;
}
void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }
void operator delete(void *memory, std::align_val_t) noexcept {
#ifdef _WIN32
  _aligned_free(memory);
#else
  std::free(memory);
#endif
}
void operator delete(void *memory, std::size_t,
                     std::align_val_t alignment) noexcept {
  operator delete(memory, alignment);
}

namespace {

/// Parses a design with one function of the given body.
class AnalysisMemory : public ::testing::Test {
protected:
  AnalysisMemory() : context(registry()) { context.loadAllAvailableDialects(); }
  static DialectRegistry registry() {
    DialectRegistry result;
    result.insert<arith::ArithDialect, cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
    return result;
  }
  /// The bytes that `analyze` allocates for the function.
  template <typename Analyze>
  uint64_t measure(const std::string &storages, const std::string &body,
                   Analyze analyze) {
    auto module = parseSourceString<ModuleOp>(
        "module attributes {native.optimization_level = 3 : i32} {\n"
        "simulation.design @d <{compute_graph = #schedule.graph<version = 1, "
        "vpi = off, workers = 1, nodes = [], edges = [], regions = ["
        "#schedule.region<kind = active, groups = []>, "
        "#schedule.region<kind = nba, groups = []>, "
        "#schedule.region<kind = observed, groups = []>, "
        "#schedule.region<kind = reactive, groups = []>, "
        "#schedule.region<kind = postponed, groups = []>]>}> {\n"
        "simulation.scope.decl 0\n" +
            storages +
            "simulation.code_unit.decl 1 in 0 function hierarchy \"f\"\n"
            "simulation.func @f(%ctx: !simulation.context "
            "{simulation.capture_kind = 0 : i32}) "
            "<{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {\n" +
            body + "simulation.return\n}\n}\n}\n",
        &context);
    if (!module) {
      ADD_FAILURE() << "the design does not parse";
      return 0;
    }
    auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
    auto function =
        *design.getBody().front().getOps<talos::sim::SimFuncOp>().begin();
    talos::analysis::HandleDataflowAnalysis handles(design);
    uint64_t before = allocated;
    analyze(function, handles);
    return allocated - before;
  }
  MLIRContext context;
};

/// Twice the size takes less than three times the memory. A state for each
/// operation with a copy of all locations takes four times as much.
void expectLinear(uint64_t half, uint64_t full) {
  EXPECT_GT(half, 0u);
  EXPECT_LT(full, 3 * half);
}

/// `count` registers that are read and written once, one after the other.
std::pair<std::string, std::string> registers(unsigned count) {
  std::string storages, body;
  for (unsigned i = 0; i != count; ++i) {
    std::string n = std::to_string(i);
    storages += "simulation.storage.decl " + n + " in 0 : i32 design\n";
    body += "%r" + n + " = simulation.context.storage %ctx[" + n +
            "] : !simulation.ref<i32>\n%v" + n + " = simulation.ref.load %r" +
            n + " : !simulation.ref<i32> -> i32\n%w" + n + " = arith.addi %v" +
            n + ", %v" + n + " : i32\nsimulation.ref.store %w" + n + " to %r" +
            n + " : i32, !simulation.ref<i32>\n";
  }
  return {storages, body};
}

TEST_F(AnalysisMemory, SourceMemoryOfManyRegisters) {
  auto run = [&](unsigned count) {
    auto [storages, body] = registers(count);
    return measure(storages, body, [](auto function, const auto &handles) {
      talos::analysis::SourceMemoryAnalysis(function, true, &handles);
    });
  };
  expectLinear(run(1024), run(2048));
}

// The known bits of one array are as many as its elements.
TEST_F(AnalysisMemory, ForwardedStateOfArrayElements) {
  auto run = [&](unsigned count) {
    std::string array =
        "!simulation.unpacked_array<0 : " + std::to_string(count - 1) +
        " x i8>";
    std::string body = "%mem = simulation.context.storage %ctx[0] : "
                       "!simulation.ref<" +
                       array + ">\n";
    for (unsigned i = 0; i != count; ++i) {
      std::string n = std::to_string(i);
      body += "%r" + n + " = simulation.ref.subelement %mem[[" + n +
              "]] : !simulation.ref<" + array + "> -> !simulation.ref<i8>\n%v" +
              n + " = simulation.ref.load %r" + n +
              " : !simulation.ref<i8> -> i8\n";
    }
    return measure(
        "simulation.storage.decl 0 in 0 : " + array + " design\n", body,
        [&](auto function, const auto &) {
          PassManager passes(&context);
          passes.addPass(talos::createTalosSimForwardActivationStatePass());
          ASSERT_TRUE(succeeded(
              passes.run(function->template getParentOfType<ModuleOp>())));
        });
  };
  expectLinear(run(1024), run(2048));
}

/// Whether the containers of LLVM allocate with the operator new of this
/// program. On macOS the library of LLVM does not call it.
bool countsContainers() {
  uint64_t before = allocated;
  llvm::DenseMap<unsigned, unsigned> map;
  map.reserve(1024);
  return allocated != before;
}

// Every value is live through all blocks.
TEST_F(AnalysisMemory, LivenessAcrossManyBlocks) {
  // This analysis uses no other containers.
  if (!countsContainers())
    GTEST_SKIP() << "the allocations of LLVM's containers are not counted";
  auto run = [&](unsigned count) {
    std::string body, uses;
    for (unsigned i = 0; i != count; ++i) {
      std::string n = std::to_string(i);
      body += "%v" + n + " = arith.constant " + n + " : i32\n";
      uses += "%w" + n + " = arith.addi %v" + n + ", %v" + n + " : i32\n";
    }
    for (unsigned i = 0; i != count; ++i) {
      std::string n = std::to_string(i);
      body += "cf.br ^bb" + n + "\n^bb" + n + ":\n";
    }
    return measure("", body + uses, [&](auto function, const auto &) {
      talos::analysis::ValueLiveness liveness;
      Region &region = function.getBody();
      for (Operation &op : region.front().without_terminator())
        EXPECT_TRUE(liveness.isLiveIn(op.getResult(0), &region.back()));
    });
  };
  expectLinear(run(1024), run(2048));
}
} // namespace
