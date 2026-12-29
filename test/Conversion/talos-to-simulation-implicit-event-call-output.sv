// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2.2, Annex A.8.2: variables appearing as write-only
// subroutine call targets join `@*`'s implicit event wait, while
// `always_comb` (9.2.2.2.1) does not watch variables that it writes.

module top;
  int q_star, q_comb, q_rand;
  task automatic e(output int r); r = 1; endtask
  always @* e(q_star);
  always @* void'(std::randomize(q_rand));
  always_comb e(q_comb);
endmodule

// CHECK: simulation.storage.decl 0 in 1 : i32 design hierarchy "top.q_star"
// CHECK: simulation.storage.decl 1 in 1 : i32 design hierarchy "top.q_comb"
// CHECK: simulation.storage.decl 2 in 1 : i32 design hierarchy "top.q_rand"
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %arg1: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}
// CHECK: simulation.suspend.change %arg1 to
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %arg1: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}
// CHECK: simulation.suspend.change %arg1 to
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %arg1: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}
// CHECK-SAME: entry_kind = 4 : i32
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return
