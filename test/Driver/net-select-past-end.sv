// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// An assignment to a constant select of a net that reaches past either end of
// the net drives the bits inside with their bits of the value, also if the
// select is wider than the net (IEEE 1800-2023 10.3.2, 11.5.1).

interface Bus;
  wire [7:0] n;
  modport drv(output .p(n[9:-2]));
endinterface

module Drive(Bus.drv x, input logic [9:0] d);
  assign x.p[8:-1] = d;
endmodule

module Child(output logic [9:0] q, input logic [9:0] d);
  assign q = d;
endmodule

module top;
  logic [9:0] d;
  wire [7:0] below, wide, both, port;
  wire [0:7] up;
  wire [1:0][3:0] rows;
  wire [3:0] high, low;
  Bus i();
  assign below[0:-2] = d[2:0];
  assign wide[9:0] = d;
  assign both[8:-1] = d;
  assign up[-1:8] = d;
  assign rows[2:0] = {2'b11, d};
  assign {high[4:2], low[1:-1]} = d[5:0];
  Child child(port[9:0], d);
  Drive drive(i, d);
  initial begin
    d = 10'h2a5;
    #1 $display("%b %b %b %b", below, wide, both, port);
    $display("%b %b %b %b %b", up, rows, high, low, i.n);
    d = 10'h15a;
    #1 $display("%b %b %b %b", below, wide, both, port);
    $display("%b %b %b %b %b", up, rows, high, low, i.n);
  end
endmodule

// CHECK: zzzzzzz1 10100101 01010010 10100101
// CHECK-NEXT: 01010010 10100101 00zz zz10 01010010
// CHECK-NEXT: zzzzzzz0 01011010 10101101 01011010
// CHECK-NEXT: 10101101 01011010 11zz zz01 10101101
