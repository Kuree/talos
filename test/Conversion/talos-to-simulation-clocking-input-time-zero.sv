// RUN: talos -emit-sim %s -o - | FileCheck %s

// A clocking block also samples its inputs at a clocking event of time zero
// (IEEE 1800-2023 14.13), so the sampler waits before the initial procedure
// that causes the event starts.
module top;
  logic clk;
  logic [3:0] data = 5;
  clocking cb @(negedge clk);
    input #0 data;
  endclocking
  initial clk = 0;
  always @(cb) $display("%0d", cb.data);
endmodule

// CHECK-LABEL: simulation.func @__talos_root
// CHECK-NOT: simulation.spawn
// CHECK: simulation.spawn @{{.*}}$clocking_input
// CHECK: simulation.spawn
