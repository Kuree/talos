// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' --test-talos-print-bytecode=metadata=true -o /dev/null 2>&1 | FileCheck %s --check-prefix=BC

// A real and a shortreal change when their bits change (9.4.2).
// CHECK-LABEL: llvm.func @observe.__talos_coro_ramp
// CHECK: llvm.call @talos_rt_v1_element_watch_group(
// CHECK: llvm.call @talos_rt_v1_element_watch_group(
// BC: site 0: signature=0 {{.*}} inputs=[1, 5, 6, 7] outputs=[3]
// BC: site 1: signature=0 {{.*}} inputs=[2, 8, 9, 10] outputs=[4]

!a = !simulation.dynamic_array<f64>
!q = !simulation.queue<f32, 0>

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @groups {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : !a design
    simulation.storage.decl 1 in 0 : !q design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.observe"
    simulation.func @observe(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!a> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %q: !simulation.ref<!q> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 4 : i32}> {
      cf.br ^wait
    ^wait:
      %x = simulation.managed.watch element %a element [0, 0, 64, 1, 0, 64] : !simulation.ref<!a>
      %y = simulation.managed.watch element %q element [1, 0, 32, 2, 0, 32] : !simulation.ref<!q>
      simulation.suspend.any %x, %y, %a, %q edges [0, 0, 0, 0] to ^wait :
        !simulation.managed_watch, !simulation.managed_watch, !simulation.ref<!a>, !simulation.ref<!q>
    }
  }
}
