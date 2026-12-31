// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The four delay modes (Annex E), for modules with and without module paths:
// an assignment with a delay of 5, a gate with 4, nets with 3 and 6, and paths of
// 2 to all of them. Each line has the mode, the delays of the module with paths,
// and those of the module without.
// CHECK: path 2 2 2 2 / 0 0 0 0
// CHECK-NEXT: distributed 5 4 3 6 / 5 4 3 6
// CHECK-NEXT: unit 1 1 1 1 / 1 1 1 1
// CHECK-NEXT: zero 0 0 0 0 / 0 0 0 0
// CHECK-NEXT: default 5 4 3 6 / 5 4 3 6

`timescale 1ns/1ns
`define BODY(P) \
  assign #5 y = a; buf #4 (z, a); wire #3 n = a; assign m = n; \
  wire #6 k; assign k = a; assign q = k; \
  P
`define PATHS specify (a => y) = 2; (a => z) = 2; (a => m) = 2; (a => q) = 2; endspecify
`define NONE
`delay_mode_path
module pp(input a, output y, z, m, q); `BODY(`PATHS) endmodule
module pn(input a, output y, z, m, q); `BODY(`NONE) endmodule
`delay_mode_distributed
module dp(input a, output y, z, m, q); `BODY(`PATHS) endmodule
module dn(input a, output y, z, m, q); `BODY(`NONE) endmodule
`delay_mode_unit
module up(input a, output y, z, m, q); `BODY(`PATHS) endmodule
module un(input a, output y, z, m, q); `BODY(`NONE) endmodule
`delay_mode_zero
module zp(input a, output y, z, m, q); `BODY(`PATHS) endmodule
module zn(input a, output y, z, m, q); `BODY(`NONE) endmodule
`resetall
`timescale 1ns/1ns
module xp(input a, output y, z, m, q); `BODY(`PATHS) endmodule
module xn(input a, output y, z, m, q); `BODY(`NONE) endmodule
module top;
  reg a;
  wire [3:0] w[10];
  int delay[10][4];
  string modes[5] = '{"path", "distributed", "unit", "zero", "default"};
  pp i0(a, w[0][0], w[0][1], w[0][2], w[0][3]);
  pn i1(a, w[1][0], w[1][1], w[1][2], w[1][3]);
  dp i2(a, w[2][0], w[2][1], w[2][2], w[2][3]);
  dn i3(a, w[3][0], w[3][1], w[3][2], w[3][3]);
  up i4(a, w[4][0], w[4][1], w[4][2], w[4][3]);
  un i5(a, w[5][0], w[5][1], w[5][2], w[5][3]);
  zp i6(a, w[6][0], w[6][1], w[6][2], w[6][3]);
  zn i7(a, w[7][0], w[7][1], w[7][2], w[7][3]);
  xp i8(a, w[8][0], w[8][1], w[8][2], w[8][3]);
  xn i9(a, w[9][0], w[9][1], w[9][2], w[9][3]);
  for (genvar g = 0; g < 10; g++)
    for (genvar h = 0; h < 4; h++)
      always @(posedge w[g][h]) delay[g][h] = $time - 20;
  initial begin
    a = 0;
    #20 a = 1;
    #20;
    foreach (modes[i])
      $display("%s %0d %0d %0d %0d / %0d %0d %0d %0d", modes[i],
               delay[2 * i][0], delay[2 * i][1], delay[2 * i][2], delay[2 * i][3],
               delay[2 * i + 1][0], delay[2 * i + 1][1], delay[2 * i + 1][2],
               delay[2 * i + 1][3]);
  end
endmodule
