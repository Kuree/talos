// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | FileCheck %s

// The error for a time slot that does not end (--converge-limit) names the
// processes that keep running by kind, position and scope. The runtime gets the
// names for the ids of the process handles, each as the offsets of what it is
// and of its scope, since many processes share either. The scope is that of the
// process itself, with the generate blocks (IEEE 1800-2023 27.4), here one with
// an escaped name (5.6.1). A code unit that is no process, as the root
// initializer, has none.

module attributes {
  coverage.metrics = ["toggle"],
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @design <{compute_graph = #schedule.graph<version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @__talos_root, block = 0, region = active, action = terminate, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @unit_0, block = 0, region = active, action = terminate, tier = native, cost = 2, lane = 0, twoState = true, effects = []>], edges = [#schedule.edge<source = 0, target = 1, kind = spawn>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = []>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>, time_precision_fs = 1000000 : i64}> {
    simulation.scope.decl 0 hierarchy "\\$root " debug "$root" {dpi_precision_femtoseconds = 1000000 : i64, dpi_unit_femtoseconds = 1000000 : i64}
    simulation.scope.decl 1 parent 0 hierarchy "scheduler_main" debug "scheduler_main" vpi_kind 32 {dpi_precision_femtoseconds = 1000000 : i64, dpi_unit_femtoseconds = 1000000 : i64}
    simulation.code_unit.decl 832639515527371617 in 0 root_initializer hierarchy "__talos_root" debug "root initializer" loc("a.sv":1:1)
    simulation.code_unit.decl 5488801650660482716 in 1 initial hierarchy "scheduler_main.\\a.b [2].$code_unit_5" debug "" loc("a.sv":3:5)
    simulation.storage.decl 0 in 1 : i1 design hierarchy "scheduler_main.flag" {
      coverage.source_authored,
      source_range = !talos.source_range<"scheduler-main.sv", 1, 1, "scheduler-main.sv", 1, 4, "">
    }
    simulation.func @__talos_root(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 832639515527371617 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 0 : i32, fragment_abi = #schedule.fragment_abi<version = 1, fragments = [0]>, home_region = 2 : i32}> {
      %0 = simulation.spawn @unit_0(%arg0) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @unit_0(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5488801650660482716 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 1 : i32, fragment_abi = #schedule.fragment_abi<version = 1, fragments = [1]>, home_region = 2 : i32}> attributes {simulation.hierarchical_name = "scheduler_main"} {
      %c1_i32 = arith.constant 1 : i32
      simulation.finish %arg0, %c1_i32
      simulation.return
    }
  }
}

// CHECK-DAG: llvm.mlir.global internal constant @__talos_process_source_ids_v1(dense<5488801650660482716> : tensor<1xi64>)
// CHECK-DAG: llvm.mlir.global internal constant @__talos_process_source_texts_v1("initial at a.sv:3:5\00scheduler_main.\\a.b [2]\00")
// CHECK-DAG: llvm.mlir.global internal constant @__talos_process_source_names_v1(dense<[0, 20]> : tensor<2xi32>)
// CHECK-LABEL: llvm.func @main
// CHECK: llvm.call @talos_rt_v1_context_configure_argv
// CHECK: %[[IDS:.*]] = llvm.mlir.addressof @__talos_process_source_ids_v1
// CHECK-NEXT: %[[NAMES:.*]] = llvm.mlir.addressof @__talos_process_source_names_v1
// CHECK-NEXT: %[[TEXTS:.*]] = llvm.mlir.addressof @__talos_process_source_texts_v1
// CHECK-NEXT: %[[COUNT:.*]] = llvm.mlir.constant(1 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_context_set_process_sources(%{{.*}}, %[[IDS]], %[[NAMES]], %[[TEXTS]], %[[COUNT]])
// CHECK-NOT: @talos_rt_v1_context_set_net_names
