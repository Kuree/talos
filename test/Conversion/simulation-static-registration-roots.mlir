// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// One static array of 300 strings has a managed root per element. Its roots
// register from the tables in one loop, like the roots of many bounds, not by
// a pair of runtime calls per element in main.
// CHECK-DAG: llvm.mlir.global internal constant @__talos_static_state_roots_v1({{\[\[}}0, 2 : i32, 0 : i32], [8, 2 : i32, 0 : i32],{{.*}}, [2392, 2 : i32, 0 : i32]]) {{.*}} : !llvm.array<300 x struct<(i64, i32, i32)>>
// CHECK-DAG: llvm.mlir.global internal constant @__talos_static_state_bounds_v1({{\[\[}}1 : i32, 300 : i32, 0, 19200]]) {{.*}} : !llvm.array<1 x struct<(i32, i32, i64, i64)>>
// CHECK-LABEL: llvm.func @main(
// CHECK-NOT: llvm.call @talos_rt_v1_gc_candidate_static_root_register(
// CHECK: llvm.call @__talos_register_static_state(
// CHECK-LABEL: llvm.func internal @__talos_register_static_state(
// CHECK: llvm.call @talos_rt_v1_gc_candidate_static_root_register(

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @registration {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "registration.root"
    simulation.storage.decl 0 in 0 : !simulation.unpacked_array<0 : 299 x !simulation.string> design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
