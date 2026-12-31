// RUN: talos -O3 %s -o %t.native && %t.native 2>&1 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc 2>&1 | FileCheck %s

// A switch inside a module takes part in what the module drives at its output,
// so the path delays it (28.8, 30.6). This also holds where the input reaches
// the output through switches alone. A switch outside has no delay.
// CHECK: 23 cmos=1
// CHECK-NEXT: 23 outside=1
// CHECK-NEXT: 25 gated=1
// CHECK-NEXT: 27 tran=1
// CHECK-NEXT: 28 around=1
// CHECK-NEXT: 43 cmos=0
// CHECK-NEXT: 43 outside=0
// CHECK-NEXT: 45 gated=z
// CHECK-NEXT: 47 tran=0
// CHECK-NEXT: 48 around=0

`timescale 1ns/1ns
module cmos_cell(input wire a, output wire y);
  supply1 on;
  supply0 off;
  cmos (y, a, on, off);
  specify (a => y) = 3; endspecify
endmodule
module around(input wire a, output wire y);
  cmos_cell u(a, y);
  specify (a => y) = 8; endspecify
endmodule
module gated(input wire en, output wire y);
  supply1 one;
  tranif1 (y, one, en);
  specify (en => y) = 5; endspecify
endmodule
module tran_cell(input wire a, output wire y);
  wire inner;
  buf (inner, a);
  tran (y, inner);
  specify (a => y) = 7; endspecify
endmodule
module top;
  logic a = 0;
  wire c, r, g, t, o;
  cmos_cell u0(a, c);
  around u1(a, r);
  gated u2(a, g);
  tran_cell u3(a, t);
  tran (c, o);
  always @(c) if ($time >= 20) $display("%0d cmos=%b", $time, c);
  always @(o) if ($time >= 20) #0 $display("%0d outside=%b", $time, o);
  always @(g) if ($time >= 20) $display("%0d gated=%b", $time, g);
  always @(t) if ($time >= 20) $display("%0d tran=%b", $time, t);
  always @(r) if ($time >= 20) $display("%0d around=%b", $time, r);
  initial begin
    #20 a = 1;
    #20 a = 0;
  end
endmodule
