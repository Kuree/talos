// RUN: talos -emit-slang %s -o %t.slang.mlir
// RUN: talos-opt %t.slang.mlir --test-talos-native-backend='scheduler=eval vpi=full timing=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: talos-opt %t.slang.mlir --test-talos-native-backend='scheduler=eval vpi=full stop-after=materialize' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2>&1 | FileCheck %s

// The two buf gates (IEEE 1800-2023 28.5, lrm-2023.txt:55198) fuse into one
// region kernel, whose activation the eval plan runs through the kernel's
// eval body. Under full VPI an application may write any net (38.34,
// lrm-2023.txt:73510), so the eval body guards its state accesses for the
// runtime's routes, while the generated evaluator runs the body's clean copy,
// without those guards, only while its owner is clean. The activation
// therefore stays in the generated hot closure (PLAN).
// PLAN: talos eval executor inventory: tier1=1 tier2=1 runtime_checkpoints=0
// PLAN-NOT: hot closure calls runtime

// CHECK-LABEL: simulation.func private @__talos_region_kernel_0_0.__talos_eval_body_0(
// CHECK: llvm.call @talos_rt_v1_static_specialization_guard
// CHECK-LABEL: simulation.func nested @__talos_region_kernel_0_0.__talos_eval_body_0.__talos_clean(
// CHECK-NOT: talos_rt_v1_static_specialization_guard
// CHECK-LABEL: simulation.func nested @__talos_region_kernel_0_0.__talos_eval_body_0.__talos_clean.__talos_two_state_0(
// CHECK-NOT: talos_rt_v1_static_specialization_guard
// CHECK: simulation.return

module top;
  reg a = 0;
  wire mid, y;
  buf first(mid, a);
  buf second(y, mid);
  always @(y) $display("%0t y=%b", $time, y);
  initial begin
    #10 a = 1;
    #20 a = 0;
  end
endmodule
