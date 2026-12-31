// RUN: talos -O3 --vpi=off --timescale=1ns/1ns --explain-scheduler --debug-check-wakeups %s -o %t.o3 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state --timescale=1ns/1ns --debug-check-wakeups %s -o %t.two
// RUN: %t.two | FileCheck %s
// RUN: talos -O3 --vpi=read --timescale=1ns/1ns %s -o %t.read
// RUN: %t.read | FileCheck %s
// RUN: talos -O0 --native-scheduler=generic --timescale=1ns/1ns %s -o %t.gen
// RUN: %t.gen | FileCheck %s

// IEEE 1800-2023 10.3.2, 16.5.1: a continuous assignment of sampled values
// needs no scheduler of its own: the generated clock loop updates it at the
// beginning of each step, and its readers run in the same step. A variable
// that a process outside the loop writes is sampled in the next step too.
// PLAN-NOT: no fast clock loop
module top;
  bit clk;
  always #5 clk = ~clk;
  logic sel = 1;
  logic [15:0] a = 1, acc = 0, idle = 3;
  logic [15:0] y1, y2, s1, s2, yi;
  assign y1 = $sampled(a);
  assign y2 = $sampled(y1);
  assign s1 = $sampled(sel) ? 16'h1111 : $sampled(s2);
  assign s2 = $sampled(sel) ? 16'h2222 : $sampled(s1);
  assign yi = $sampled(idle);
  int rises = 0;
  always @(posedge y1[2]) rises = rises + 1;
  always @(posedge clk) begin
    sel <= 0;
    a <= a + 1;
    if (a >= 3)
      acc <= acc + y1 + (s1 ^ s2);
  end
  // The edge k reads y1=k; 18 of the 20 edges add y1 and 3333. s1 and s2 swap
  // in each of the 40 steps from 10 to 202.
  // CHECK: 202 acc=9a65 y1=21 y2=21 s1=1111 s2=2222 yi=3 rises=3
  // CHECK-NEXT: 212 yi=3
  // CHECK-NEXT: 215 yi=42
  initial begin
    #202 $strobe("%0t acc=%h y1=%0d y2=%0d s1=%h s2=%h yi=%0d rises=%0d",
                 $time, acc, y1, y2, s1, s2, yi, rises);
    #10 idle = 42;
    $strobe("%0t yi=%0d", $time, yi);
    #3 $strobe("%0t yi=%0d", $time, yi);
    #1 $finish(0);
  end
endmodule
