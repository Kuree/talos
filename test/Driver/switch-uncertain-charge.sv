// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk
// RUN: %t.chk | FileCheck %s

// An uncertain bidirectional connection (control x or z) between a trireg in
// the capacitive state and an active driver of the same logic value preserves
// that known value instead of discarding the stored charge (IEEE 1800-2023
// 6.6.4, 28.8, 28.12.2, 28.15.2).
// CHECK: t30 path=11 plain=11 zero=00 opp=11
// CHECK-NEXT: t50 path=11 641 641 plain=11 641 641 zero=00 640 640 opp=xx
// CHECK-NEXT: t70 path=11 641 641 plain=11 641 641 zero=00 640 640 opp=xx
// CHECK-NEXT: t90 path=11 St1 St1 plain=11 St1 St1 zero=00 St0 St0 opp=00
// CHECK-NEXT: extra=0

`timescale 1ns/1ns
module leaf_path (input wire a, c, inout wire d, output wire y);
  trireg (large) s;
  assign s = a;
  tranif1 (s, d, c);
  tran (y, s);
  specify
    (a, c *> y) = 4;
  endspecify
endmodule

module leaf_plain (input wire a, c, inout wire d, output wire y);
  trireg (large) s;
  assign s = a;
  tranif1 (s, d, c);
  tran (y, s);
endmodule

module top;
  logic a1 = 1, a0 = 0, c = 0;
  wire d1p = 1'b1, d10 = 1'b1, d0z = 1'b0, d0o = 1'b0;
  wire yp, y0, yz, yo;
  leaf_path up (a1, c, d1p, yp);
  leaf_plain u0 (a1, c, d10, y0);
  leaf_path uz (a0, c, d0z, yz);
  leaf_path uo (a1, c, d0o, yo);

  int extra = 0;
  always @(up.s or yp or u0.s or y0 or uz.s or yz)
    if ($time > 30)
      extra++;

  initial begin
    #20 a1 = 1'bz; a0 = 1'bz;
    #10 $display("t30 path=%b%b plain=%b%b zero=%b%b opp=%b%b",
                 up.s, yp, u0.s, y0, uz.s, yz, uo.s, yo);
    #10 c = 1'bx;
    #10 $display("t50 path=%b%b %v %v plain=%b%b %v %v zero=%b%b %v %v opp=%b%b",
                 up.s, yp, up.s, yp, u0.s, y0, u0.s, y0, uz.s, yz, uz.s, yz,
                 uo.s, yo);
    #10 c = 1'bz;
    #10 $display("t70 path=%b%b %v %v plain=%b%b %v %v zero=%b%b %v %v opp=%b%b",
                 up.s, yp, up.s, yp, u0.s, y0, u0.s, y0, uz.s, yz, uz.s, yz,
                 uo.s, yo);
    #10 c = 1'b1;
    #10 $display("t90 path=%b%b %v %v plain=%b%b %v %v zero=%b%b %v %v opp=%b%b",
                 up.s, yp, up.s, yp, u0.s, y0, u0.s, y0, uz.s, yz, uz.s, yz,
                 uo.s, yo);
    $display("extra=%0d", extra);
    $finish(0);
  end
endmodule
