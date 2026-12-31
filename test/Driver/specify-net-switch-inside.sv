// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two
// RUN: %t.two | FileCheck %s

// A switch at an output of its own module is on the inside of the path there
// (IEEE 1800-2023 28.7, 30.6): it reads and drives what the module has, before
// the delay of that path. This holds for a MOS switch, also with a delay of its
// own, for a two-way switch, beside a net with a delay, and for one bit or a
// part of a vector.
// CHECK: 21 mos z=1
// CHECK-NEXT: 22 late z=1
// CHECK-NEXT: 23 mos y=1
// CHECK-NEXT: 24 tran z=1
// CHECK-NEXT: 25 part 00110000
// CHECK-NEXT: 26 part 00111100
// CHECK-NEXT: 27 slow y=1
// CHECK-NEXT: 41 mos z=0
// CHECK-NEXT: 42 late z=0
// CHECK-NEXT: 43 mos y=0
// CHECK-NEXT: 44 tran z=0
// CHECK-NEXT: 45 part 00001100
// CHECK-NEXT: 46 part 00000000
// CHECK-NEXT: 47 slow y=0
// CHECK-NOT: {{[0-9]}}

`timescale 1ns/1ns
module mos (input wire a, output wire y, z, late);
  assign y = a;
  nmos (z, y, 1'b1);
  nmos #2 (late, y, 1'b1);
  specify
    (a => y) = 3;
    (a => z) = 1;
    (a => late) = 1;
  endspecify
endmodule
module both (input wire a, inout wire y, z);
  assign y = a;
  tran (y, z);
  specify
    (a => y) = 8;
    (a => z) = 4;
  endspecify
endmodule
// The net with the delay changes at 22, before the path lets the value out.
module slow (input wire a, output wire y);
  wire #2 w;
  assign w = a;
  tran (w, y);
  specify (a => y) = 7; endspecify
endmodule
module part (input wire a, inout wire [7:0] y);
  wire m;
  assign y[7:6] = 2'b00, y[1:0] = 2'b00, m = a, y[5:4] = {2{a}};
  tran (y[2], m);
  tran (m, y[3]);
  specify
    (a *> y[5:4]) = 5;
    (a *> y[3:2]) = 6;
  endspecify
endmodule

module top;
  logic a = 0;
  wire my, mz, ml, ty, tz, sy;
  wire [7:0] p;
  mos u0 (a, my, mz, ml);
  both u1 (a, ty, tz);
  slow u2 (a, sy);
  part u3 (a, p);
  always @(my) if ($time > 9) $display("%0d mos y=%b", $time, my);
  always @(mz) if ($time > 9) $display("%0d mos z=%b", $time, mz);
  always @(ml) if ($time > 9) $display("%0d late z=%b", $time, ml);
  always @(tz) if ($time > 9) $display("%0d tran z=%b", $time, tz);
  always @(sy) if ($time > 9) $display("%0d slow y=%b", $time, sy);
  always @(p) if ($time > 9) $display("%0d part %b", $time, p);
  initial begin
    #20 a = 1;
    #20 a = 0;
    #20 $finish(0);
  end
endmodule
