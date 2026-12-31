// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 10.4.2, 11.5.1, 25.5.4: a nonblocking assignment to a bit or
// part of a modport expression with a concatenation gives the same result as
// on a vector, through a port and through a virtual interface. The value and
// the index are those of the statement; bits that are not selected keep the
// value that they have when the update is made.
// CHECK: same=1200 port=1200 virtual=1200 rest=01,10,000101
// CHECK-NEXT: value=a3c1
// CHECK-NEXT: delay=ff5f
// CHECK-NEXT: wait=0000
// CHECK-NEXT: event=0480
// CHECK-NEXT: order=0100 calls=1
// CHECK-NEXT: outside=0100
// CHECK-NEXT: comb=1,2

typedef enum logic [1:0] {E0, E1, E2, E3} state_t;
typedef struct packed { logic [2:0] h; bit [1:0] l; } pair_t;

interface Mixed(input bit clk);
  logic [4:0] a;
  bit [0:3] b;
  pair_t s;
  state_t e;
  logic [1:0][2:0] p;
  logic [7:0] u[2];
  modport m(output .o({a, b, s, e, p, {u[1][5:2], u[0][7:6]}}), input clk);
  wire [27:0] all = {a, b, s, e, p, u[1][5:2], u[0][7:6]};
  initial begin
    {a, b, s, e, p} = '0;
    u[0] = 8'h05;
    u[1] = 8'h42;
  end
endinterface

`define FORMS(o) \
  case (n % 12) \
    0: o[i] <= v[0]; \
    1: o[i +: 7] <= v[6:0]; \
    2: o[i -: 9] <= v[8:0]; \
    3: o[24:3] <= v[21:0]; \
    4: o <= v; \
    5: o[k] <= v[0]; \
    6: o[k +: 12] <= v[11:0]; \
    7: begin \
      o[i +: 5] <= v[4:0]; \
      o[i + 2 +: 5] <= v[9:5]; \
      o[k] <= v[10]; \
    end \
    8: o[i +: 40] <= {12'h5a5, v}; \
    9: o[20] <= v[0]; \
    10: o[15 -: 3] <= v[2:0]; \
    11: o[26 +: 6] <= v[5:0]; \
  endcase

module ThroughPort(Mixed.m x, input int n, i, input logic [27:0] v,
                   input logic [4:0] k);
  always @(posedge x.clk) `FORMS(x.o)
endmodule

module Plain(input bit clk, input int n, i, input logic [27:0] v,
             input logic [4:0] k);
  logic [27:0] o = '0;
  always @(posedge clk) `FORMS(o)
endmodule

interface Halves;
  logic [7:0] a, b;
  modport m(output .o({a, b}), input .r({a, b}));
endinterface

module Timing(Halves.m x);
  int i, calls;
  logic [3:0] v;
  event e;
  function int index(int value);
    calls++;
    return value;
  endfunction
  initial begin
    #10000;
    x.o = 0;
    i = 6;
    v = 4'hf;
    x.o[i +: 4] <= v;
    i = 0;
    v = 0;
    x.o[15:12] = 4'ha;
    x.o[0] = 1;
    #1 $display("value=%h", x.r);
    i = 4;
    x.o[i +: 4] <= #2 4'h5;
    i = 0;
    #1 x.o = 16'hffff;
    #2 $display("delay=%h", x.r);
    i = 7;
    v = 4'h9;
    x.o[i +: 4] <= @e v;
    i = 0;
    v = 0;
    x.o = 0;
    #1 $display("wait=%h", x.r);
    ->e;
    #1 $display("event=%h", x.r);
    x.o = 0;
    x.o[9:6] <= 4'hf;
    x.o[9:6] <= 4'h0;
    x.o[8:7] <= 2'b11;
    x.o[index(7)] <= 1'b0;
    #1 $display("order=%h calls=%0d", x.r, calls);
    i = 16;
    x.o[i] <= 1;
    x.o[-i +: 4] <= 4'hf;
    #1 $display("outside=%h", x.r);
  end
endmodule

// always_comb does not wait for the bits that it writes (9.2.2.2.1), but waits
// for the others.
module Comb(input logic v);
  event e;
  Halves h();
  int runs = 0;
  Inner inner(h, e, v);
  initial #10100 begin
    ->e;
    #1 $write("comb=%0d", inner.runs);
    h.b[7] = 1;
    #1 $display(",%0d", inner.runs);
    $finish;
  end
endmodule

module Inner(Halves.m x, input event e, input logic v);
  int runs = 0;
  logic [7:0] seen;
  always_comb begin
    runs++;
    x.o[1:0] <= @e {v, 1'b1};
    seen = x.r[7:0];
  end
endmodule

module top;
  bit clk;
  int n, i, same, port, through;
  logic [27:0] v;
  logic [4:0] k;
  Mixed x(clk), y(clk);
  ThroughPort first(x, n, i, v, k);
  Plain plain(clk, n, i, v, k);
  virtual Mixed.m m = y;
  always @(posedge clk) `FORMS(m.o)
  Halves h();
  Timing timing(h);
  Comb comb(1'b0);
  initial begin
    for (n = 0; n < 1200; n++) begin
      i = $urandom_range(0, 70) - 20;
      v = $urandom;
      k = $urandom;
      if (n % 50 == 0) i = 32'h80000000;
      if (n % 50 == 1) i = 32'h7fffffff;
      #1 clk = 1;
      #1 clk = 0;
      port += x.all === plain.o;
      through += y.all === plain.o;
      same += x.all === y.all;
    end
    $display("same=%0d port=%0d virtual=%0d rest=%b,%b,%b", same, port, through,
             x.u[1][7:6], x.u[1][1:0], x.u[0][5:0]);
  end
endmodule
