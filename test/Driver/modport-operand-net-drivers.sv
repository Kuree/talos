// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A continuous assignment to a part of a modport expression drives exactly the
// bits of the nets that the select names (IEEE 1800-2023 10.3.2, 11.5.1,
// 25.5.4). Nothing else drives the other bits, which matters for uwire nets
// (6.6.2), for two-state simulation and for $countdrivers (D.2).

typedef struct packed { logic [3:0] hi, lo; } pair_t;
typedef struct packed { pair_t p; logic [3:0] k; } nest_t;

interface Bus;
  wire [3:0] a, b, c, e, n, m, k;
  uwire [3:0] ua, ub;
  wire [3:0] g[2];
  wire one, two;
  logic [3:0] va, vb;
  modport drv(output .p({a, b}), .q({{c, e[3:2]}, e[1:0]}), .u({ua, ub}),
              .w(nest_t'{pair_t'{n, m}, k}), .g({g[0], g[1]}),
              .s({one, two}), .v({va, vb}));
endinterface

module Low(Bus.drv x, input logic [3:0] d);
  assign x.p[3:0] = ~d;
  assign x.q[2:0] = d[2:0];
  assign x.u[5:0] = {~d[1:0], d};
  assign x.w.p.lo = ~d;
  assign x.w.k = d;
  assign x.g[1:0] = d[1:0];
  assign x.s[0] = d[0];
  assign x.v[3:0] = ~d;
endmodule

module High(Bus.drv x, input logic [3:0] d);
  assign x.p[7:4] = d;
  // The bits above the range do not exist.
  assign x.q[9:3] = {2'b11, d[0], d};
  assign x.u[7:6] = d[3:2];
  assign x.w.p.hi = d;
  assign x.g[7:2] = {d, d[3:2]};
  assign x.s[1] = d[1];
  assign x.v[7:4] = d;
endmodule

module top;
  logic [3:0] d = 4'b0110;
  wire [7:0] part, gates;
  int forced, count, zeros, ones;
  bit many;
  Bus i();
  Low low(i, d);
  High high(i, d);
  assign part[9:6] = {2'b00, d[1:0]};
  assign part[5:0] = {d, 2'b01};
  assign part[12:9] = 4'b1111;
  not low_gates[2:0](gates[1:-1], d[2:0]);
  bufif1 high_gates[1:0](gates[8:7], d[1:0], 1'b1);
  assign gates[6:2] = {d, 1'b1};

  task show;
    $display("%b_%b %b_%b %b_%b", i.a, i.b, i.c, i.e, i.ua, i.ub);
    $display("%b_%b_%b %b_%b %b%b %b_%b %b %b", i.n, i.m, i.k, i.g[0], i.g[1],
             i.one, i.two, i.va, i.vb, part, gates);
  endtask

  initial begin
    #1 show;
    many = $countdrivers(i.one, forced, count, zeros, ones);
    $display("%0d %0d %0d %0d %0d", many, forced, count, zeros, ones);
    d = 4'b1011;
    #1 show;
    $finish;
  end
endmodule

// CHECK: 0110_1001 0011_0110 0101_0110
// CHECK-NEXT: 0110_1001_0110 0110_0110 10 0110_1001 10011001 00110100
// CHECK-NEXT: 0 0 1 0 1
// CHECK-NEXT: 1011_0100 1101_1011 1000_1011
// CHECK-NEXT: 1011_0100_1011 1011_1011 11 1011_0100 11101101 11011110
