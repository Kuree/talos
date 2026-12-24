// RUN: %talos -O0 --vpi=off --debug-check-wakeups %s -o %t && %t | FileCheck %s
// RUN: %talos -O2 --vpi=off --debug-check-wakeups %s -o %t.o2 && %t.o2 | FileCheck %s

// Port d of the second module watches n and never reads it (IEEE 1800-2023
// 10.3.2). Generated code does not run it for a change of n, which could change
// nothing. --debug-check-wakeups reports no lost wake-up for that.
// CHECK: c8 7a 13
module stage(input clk, input [7:0] d, output logic [7:0] q);
  logic [7:0] a = 0, b = 0, c = 0;
  initial q = 0;
  always @(posedge clk) begin
    a <= d;
    b <= a + 3;
    c <= c + b;
    q <= c ^ a;
  end
endmodule
module debug_check_wakeups_unread_input;
  bit clk;
  logic [7:0] n = 0;
  wire [7:0] q[2];
  for (genvar i = 0; i < 2; i++) stage s(clk, i ? q[i - 1] : n, q[i]);
  always #5 clk = ~clk;
  always @(posedge clk) n <= n + 1;
  initial #2003 begin
    $display("%h %h %h", n, q[0], q[1]);
    $finish;
  end
endmodule
