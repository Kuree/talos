// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen
// RUN: %t.gen | FileCheck %s

// The input of a switch in a nested module and the timestamp from which the
// child's specify path counts must stay on the same side of the parent's path
// delay (IEEE 1800-2023 28.7, 28.8, 30.5.3, 30.6).
// CHECK: 23 y=1111 m=1
// CHECK-NEXT: 27 z0=1
// CHECK-NEXT: 30 z=1111
// CHECK-NEXT: 43 y=0000 m=0
// CHECK-NEXT: 47 z0=0
// CHECK-NEXT: 50 z=0000
// CHECK-NEXT: 85 rev_y=1
// CHECK-NOT: {{[0-9]}}

`timescale 1ns/1ns
module inner_mos(input wire i, output wire o);
  nmos (o, i, 1'b1);
  specify (i => o) = 7; endspecify
endmodule
module inner_mos_d2(input wire i, output wire o);
  nmos #2 (o, i, 1'b1);
  specify (i => o) = 7; endspecify
endmodule
module inner_tran(inout wire i, output wire o);
  tran (o, i);
  specify (i => o) = 7; endspecify
endmodule
module inner_bidi(inout wire i, inout wire o);
  tran (o, i);
  specify
    (i => o) = 7;
    (o => i) = 7;
  endspecify
endmodule
module inner_mos_out(inout wire p0, inout wire p1, input wire p2);
  nmos (p1, p2, 1'b1);
  assign p0 = p1;
  specify (p1 => p0) = 9; endspecify
endmodule

module dut_mos(input wire a, output wire y, z);
  assign y = a;
  inner_mos u(y, z);
  specify (a => y) = 3; endspecify
endmodule
module dut_mos0(input wire a, output wire y, z);
  assign y = a;
  inner_mos u(y, z);
  specify (a => y) = 0; endspecify
endmodule
module dut_mos_d2(input wire a, output wire y, z);
  assign y = a;
  inner_mos_d2 u(y, z);
  specify (a => y) = 3; endspecify
endmodule
module dut_tran(input wire a, output wire y, z);
  assign y = a;
  inner_tran u(y, z);
  specify (a => y) = 3; endspecify
endmodule
module dut_bidi(input wire a, inout wire y, inout wire z);
  assign y = a;
  inner_bidi u(y, z);
  specify
    (a => y) = 3;
    (z => y) = 10;
  endspecify
endmodule
module dut_mos_out(input wire a, inout wire y);
  wire t0;
  inner_mos_out u(t0, y, a);
  specify (a => y) = 3; endspecify
endmodule

module top;
  logic a = 1'b0, drive_z = 1'bz;
  wire y1, z1, y2, z2, y3, z3, y4, z4, y0, z0, ym;
  assign z4 = drive_z;
  dut_mos u1(a, y1, z1);
  dut_mos_d2 u2(a, y2, z2);
  dut_tran u3(a, y3, z3);
  dut_bidi u4(a, y4, z4);
  dut_mos0 u0(a, y0, z0);
  dut_mos_out u5(a, ym);

  always @(y1, y2, y3, y4, ym) if ($time > 10 && $time < 55)
    $strobe("%0d y=%b%b%b%b m=%b", $time, y1, y2, y3, y4, ym);
  always @(z0) if ($time > 10 && $time < 55)
    $strobe("%0d z0=%b", $time, z0);
  always @(z1, z2, z3, z4) if ($time > 10 && $time < 55)
    $strobe("%0d z=%b%b%b%b", $time, z1, z2, z3, z4);
  always @(y4) if ($time > 70)
    $strobe("%0d rev_y=%b", $time, y4);

  initial begin
    #20 a = 1'b1;
    #20 a = 1'b0;
    #15 a = 1'bz;
    #20 drive_z = 1'b1;
    #20 $finish(0);
  end
endmodule
