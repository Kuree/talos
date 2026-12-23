// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-value-change-registers-time.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=read %s %t.so -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s %t.so -o %t
// RUN: %t | FileCheck %s

// From time 45 on, a value change callback, which runs inside a step of the
// generated clock loop, registers a callback: at a rise one for cbAfterDelay a
// time unit ahead, at a fall one for cbNextSimTime. The loop hands back in
// time for both: at a time that is no clock edge, and before the events of the
// next edge (IEEE 1800-2023 38.36.2, lrm-2023.txt:74377-74379).
// CHECK: change t=45 gated=1
// CHECK-NEXT: after t=46
// CHECK-NEXT: change t=50 gated=0
// CHECK-NEXT: next t=55
// CHECK-NEXT: change t=55 gated=1
// CHECK-NEXT: after t=56
// CHECK-NEXT: change t=60 gated=0
// CHECK-NEXT: next t=65
// CHECK-NEXT: change t=65 gated=1
// CHECK-NEXT: after t=66
// CHECK-NEXT: change t=70 gated=0
// CHECK-NEXT: next t=74
// CHECK-NEXT: final n=7
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, other, on = 1;
  int n = 0, m = 0, k = 0;
  wire gated = clk & on;
  always #5 clk = !clk;
  always #10 other = !other;
  always @(posedge clk) n <= n + 1;
  always @(posedge gated) k <= k + 1;
  always @(posedge other) m <= m + n;
  always @(negedge clk) on <= n != 3;
  initial #74 $finish;
  final $display("final n=%0d", n);
endmodule
