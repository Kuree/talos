// RUN: talos -O0 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s

// An edge of a vector is one of its least significant bit (IEEE 1800-2023
// 9.4.2). At 5 only other bits of q rise and fall, so that no block with an edge
// has its event then: `##0` and synchronous drives wait for the one at 15
// (14.11, 14.16). Any change of q is the event of `any`.
// CHECK: any 5
// CHECK-NEXT: both 15
// CHECK-NEXT: drive 15
// CHECK-NEXT: rise 15
// CHECK-NEXT: fall 25

module top;
  bit [69:0] q = 70'h20;
  bit tick, y;
  int at[5];
  clocking rise @(posedge q); output y; endclocking

  initial begin
    #5 q <= {1'b1, 68'b1, 1'b0};
    tick <= 1;
    #10 q[0] <= 1;
    #10 q[0] <= 0;
  end
  a u_any(tick, q, at[0]);
  b u_both(tick, q, at[1]);
  c u_rise(tick, q, at[3]);
  d u_fall(tick, q, at[4]);
  initial begin @(tick); rise.y <= 1; end
  always @(y) at[2] = $time;
  final
    $display("any %0d\nboth %0d\ndrive %0d\nrise %0d\nfall %0d", at[0], at[1],
             at[2], at[3], at[4]);
endmodule

module a(input bit tick, input bit [69:0] q, output int at);
  default clocking cb @(q); endclocking
  initial begin @(tick); ##0 at = $time; end
endmodule
module b(input bit tick, input bit [69:0] q, output int at);
  default clocking cb @(edge q); endclocking
  initial begin @(tick); ##0 at = $time; end
endmodule
module c(input bit tick, input bit [69:0] q, output int at);
  default clocking cb @(posedge q); endclocking
  initial begin @(tick); ##0 at = $time; end
endmodule
module d(input bit tick, input bit [69:0] q, output int at);
  default clocking cb @(negedge q); endclocking
  initial begin @(tick); ##0 at = $time; end
endmodule
