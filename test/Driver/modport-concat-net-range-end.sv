// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// A continuous assignment to a part of a modport expression drops the bits that
// are outside of the expression (IEEE 1800-2023 11.5.1, 25.5.4).

interface Bus;
  wire [3:0] a, b, c, e, m, n;
  modport drv(output .p({a, b}), .q({c, e}), .r({m, n}));
endinterface

module Drive(Bus.drv x, input logic [3:0] d);
  assign x.p[9:3] = {3'b110, d};
  assign x.q[9:8] = d[1:0];
  assign {x.r[9:7], x.r[1]} = d;
endmodule

module top;
  logic [3:0] d = 4'b0101;
  Bus i();
  Drive drive(i, d);
  initial begin
    #1 $display("%b%b %b%b %b%b", i.a, i.b, i.c, i.e, i.m, i.n);
    d = 4'b1010;
    #1 $display("%b%b %b%b %b%b", i.a, i.b, i.c, i.e, i.m, i.n);
  end
endmodule

// CHECK: 00101zzz zzzzzzzz 0zzzzz1z
// CHECK-NEXT: 01010zzz zzzzzzzz 1zzzzz0z
