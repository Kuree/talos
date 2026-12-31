// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// Owned, unowned, and part-renewed container and associative writes lower to
// the unified element write runtime entry point with flag bits on native
// lowering and encode cleanly for bytecode.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @container_write_owned {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 9930000 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 9930001 in 0 initial hierarchy "top.initial"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 9930000 : i64}> {
      %process = simulation.spawn @initial(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 9930001 : i64}> {
      %zero = arith.constant 0 : i64
      %key = arith.constant 1 : i32
      %inner = simulation.container.create %zero <{
        type_id = 9930002 : i64, container_kind = #simulation.container_kind<queue>,
        element_kind = #simulation.element_kind<bits>,
        element_flags = #simulation.element_flags<none>, value_size = 4 : i64,
        alignment = 4 : i64, bit_width = 32 : i64, bound = -1 : i64,
        trace_offsets = array<i64>, trace_kinds = array<i32>
      }> : (i64) -> !simulation.queue<i32, 0>
      %outer = simulation.container.create %zero <{
        type_id = 9930003 : i64, container_kind = #simulation.container_kind<queue>,
        element_kind = #simulation.element_kind<container_handle>,
        element_flags = #simulation.element_flags<none>, value_size = 8 : i64,
        alignment = 8 : i64, bit_width = 0 : i64, bound = -1 : i64,
        trace_offsets = array<i64>, trace_kinds = array<i32>
      }> : (i64) -> !simulation.queue<!simulation.queue<i32, 0>, 0>
      %assoc = simulation.assoc.create <{
        type_id = 9930004 : i64,
        element_kind = #simulation.element_kind<container_handle>,
        element_flags = #simulation.element_flags<none>, value_size = 8 : i64,
        alignment = 8 : i64, bit_width = 0 : i64,
        trace_offsets = array<i64>, trace_kinds = array<i32>,
        key_kind = #simulation.assoc_key_kind<signed>, key_width = 32 : i64
      }> : () -> !simulation.assoc_array<i32, !simulation.queue<i32, 0>, true, false>
      %nan = arith.constant true
      simulation.container.write %outer, %zero, %inner :
          (!simulation.queue<!simulation.queue<i32, 0>, 0>, i64, !simulation.queue<i32, 0>) -> ()
      simulation.container.write %outer, %zero, %inner <{owned}> :
          (!simulation.queue<!simulation.queue<i32, 0>, 0>, i64, !simulation.queue<i32, 0>) -> ()
      simulation.container.write %outer, %zero, %inner, %nan <{owned}> :
          (!simulation.queue<!simulation.queue<i32, 0>, 0>, i64, !simulation.queue<i32, 0>, i1) -> ()
      simulation.assoc.write %assoc, %key, %inner :
          (!simulation.assoc_array<i32, !simulation.queue<i32, 0>, true, false>, i32, !simulation.queue<i32, 0>) -> ()
      simulation.assoc.write %assoc, %key, %inner <{owned}> :
          (!simulation.assoc_array<i32, !simulation.queue<i32, 0>, true, false>, i32, !simulation.queue<i32, 0>) -> ()
      simulation.assoc.write %assoc, %key, %inner, %nan <{owned}> :
          (!simulation.assoc_array<i32, !simulation.queue<i32, 0>, true, false>, i32, !simulation.queue<i32, 0>, i1) -> ()
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @initial(
// CHECK: llvm.call @talos_rt_v1_assoc_create_typed
// CHECK: llvm.mlir.constant(0 : i64) : i64
// CHECK-NEXT: %[[F0:.+]] = llvm.mlir.constant(0 : i32) : i32
// CHECK-NEXT: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[F0]])
// CHECK: %[[F1:.+]] = llvm.mlir.constant(1 : i32) : i32
// CHECK-NEXT: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[F1]])
// CHECK: %[[F2:.+]] = llvm.or {{.*}}, {{.*}} : i32
// CHECK-NEXT: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[F2]])
// CHECK: %[[F3:.+]] = llvm.mlir.constant(8 : i32) : i32
// CHECK-NEXT: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[F3]])
// CHECK: %[[F4:.+]] = llvm.mlir.constant(9 : i32) : i32
// CHECK-NEXT: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[F4]])
// CHECK: %[[F5:.+]] = llvm.or {{.*}}, {{.*}} : i32
// CHECK-NEXT: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[F5]])
