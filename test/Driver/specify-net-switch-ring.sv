// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.two
// RUN: %t.two | FileCheck %s --check-prefix=CHECK --check-prefix=TWO

// Two cells side by side conduct both ways between two nets, each with its own
// path delay (IEEE 1800-2023 28.8, 30.5.3, 30.6). A drive that comes back over
// the other cell is no second drive. So a net follows its driver at once, the
// other one is unknown while the cells pass on different values, and both let go
// when the driver does. The nets are single bits and vectors of 65 and 130 bits
// with descending and ascending ranges.
// CHECK: 20 1 0
// FOUR-NEXT: 22 1 x
// CHECK-NEXT: 25 1 1
// CHECK-NEXT: 40 0 1
// FOUR-NEXT: 42 0 x
// TWO-NEXT: 42 0 0
// FOUR-NEXT: 45 0 0
// FOUR-NEXT: 60 z 0
// FOUR-NEXT: 65 z z
// CHECK-NEXT: 80 1 {{[z0]}}
// FOUR-NEXT: 82 1 1
// TWO-NEXT: 82 1 1
// CHECK-NEXT: end
// CHECK-NOT: differs

`timescale 1ns/1ns
module fast #(int W = 1) (inout wire [W-1:0] a, inout wire [0:W-1] y);
  tran t [W-1:0] (y, a);
  specify
    (a => y) = 2;
    (y => a) = 2;
  endspecify
endmodule
module slow #(int W = 1) (inout wire [W-1:0] a, inout wire [0:W-1] y);
  tran t [W-1:0] (y, a);
  specify
    (a => y) = 5;
    (y => a) = 5;
  endspecify
endmodule

module pair #(int W = 1) (input logic v, on);
  wire [W-1:0] a;
  wire [0:W-1] b;
  assign a = on ? {W{v}} : {W{1'bz}};
  fast #(W) f (a, b);
  slow #(W) s (a, b);
endmodule

module top;
  logic v = 0, on = 1;
  pair p1 (v, on);
  pair #(65) p65 (v, on);
  pair #(130) p130 (v, on);

  logic [1:0] was;
  always @(p1.a, p1.b) if ($time >= 20) begin
    if ({p1.a, p1.b} !== was) $strobe("%0d %b %b", $time, p1.a, p1.b);
    was = {p1.a, p1.b};
  end
  always #1 begin
    #0;
    if (p65.a !== {65{p1.a}} || p65.b !== {65{p1.b}} ||
        p130.a !== {130{p1.a}} || p130.b !== {130{p1.b}})
      $display("%0d differs %b %b", $time, p65.a, p130.b);
  end
  initial begin
    #20 v = 1;
    #20 v = 0;
    #20 on = 0;
    #20 v = 1; on = 1;
    #20 $display("end");
    $finish;
  end
endmodule
