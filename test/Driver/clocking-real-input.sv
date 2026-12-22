// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A clocking block may sample and drive real variables (IEEE 1800-2023 14.3,
// 14.13).
module top;
  timeunit 1ns;
  bit clk;
  real r = 1.5, o;
  shortreal s = 0.5;
  always #5 clk = ~clk;
  clocking cb @(posedge clk);
    input r, s;
    input #0 z = r;
    input #2 late = r;
    output o;
  endclocking
  initial begin
    @(cb);
    // CHECK: 1.5 0.5 1.5 1.5
    $display("%g %g %g %g", cb.r, cb.s, cb.z, cb.late);
    #9 r = 2.5;
    s = -0.25;
    // CHECK-NEXT: 1.5 0.5
    $display("%g %g", cb.r, cb.s);
    cb.o <= 3.5;
    @(cb);
    // The sample of two time units before the edge is still the old value.
    // CHECK-NEXT: 2.5 -0.25 2.5 1.5
    $display("%g %g %g %g", cb.r, cb.s, cb.z, cb.late);
    #1;
    // CHECK-NEXT: 3.5
    $display("%g", o);
    $finish(0);
  end
endmodule
