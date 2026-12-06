// RUN: talos %s -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// primitive-cohort-wake-fork.sv under the default settings. The clocked
// counter makes the default scheduler choose the eval plan, so the two buf
// gates (IEEE 1800-2023 28.5, lrm-2023.txt:55198; no delay, 28.16,
// lrm-2023.txt:56479) run first as the plan's direct activation and, after
// the fork at 20, as the runtime's resume of their kernel. y follows every
// change of a. The generic twin (primitive-cohort-wake-default-generic.test)
// expects the same output.
// CHECK: 0 y=0
// CHECK-NEXT: 10 y=1
// CHECK-NEXT: 20 y=0
// CHECK-NEXT: 30 y=1
// CHECK-NEXT: 40 y=0
// CHECK-NEXT: n=25
// CHECK-NOT: never
// DIAG: talos-signal-diagnostics {{.*}} eval_dispatches={{[1-9][0-9]*}}

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire mid, y;
  bit clk;
  int n = 0;
  buf first(mid, a);
  buf second(y, mid);
  always @(y) $display("%0t y=%b", $time, y);
  always #1 clk = !clk;
  always_ff @(posedge clk) n <= n + 1;
  initial begin
    #10 a = 1;
    #10 fork #100 $display("never"); join_none
    a = 0;
    #10 a = 1;
    #10 a = 0;
    #10 $display("n=%0d", n);
    $finish;
  end
endmodule
