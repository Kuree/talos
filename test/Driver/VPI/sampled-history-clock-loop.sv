// RUN: talos --std=1800-2023 -O3 --vpi=full %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s

// The first $past of a variable that only a VPI client can write changes once
// (IEEE 1800-2023 16.9.3). Its process then asks the runtime for one time step.
// The generated clock loop comes back after that step and runs the other ones.
// CHECK-NOT: reason=deoptimize
// CHECK: 1007
// CHECK-NOT: reason=deoptimize
// CHECK: scheduler_iterations={{[0-9][0-9]?}} {{.*}}
// CHECK-NOT: reason=deoptimize
module top;
  bit c;
  int q, y;
  int a = 7;
  always #3 c = !c;
  always @(posedge c) q <= q + 1;
  default clocking cb @(posedge c);
  endclocking
  always_comb y = $past(a);
  initial begin
    #5999;
    $display("%0d", q + y);
    $finish(0);
  end
endmodule
