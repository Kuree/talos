// RUN: talos -O3 --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s

// The clock loop can compare the known ones of the updated range directly
// (6.11.2, 7.3.1). Reading the initial X through b gives zero.
// PLAN-NOT: no fast clock loop
// CHECK: 64 64
module top;
  typedef union packed { bit [15:0] b; logic [15:0] l; } U;
  U u;
  bit clk;
  int out;
  always #2 clk = !clk;
  always @(posedge clk) u.b <= u.b + 1;
  always_comb begin
    out = 0;
    if (u.b != 0) out = u.b;
  end
  initial begin
    #257 $display("%0d %0d", u.b, out);
    $finish(0);
  end
endmodule
