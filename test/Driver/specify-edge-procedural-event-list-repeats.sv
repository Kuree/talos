// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 30.4.3: an edge-sensitive path delays the output at every
// such edge of its source, not only at the first one. A posedge member of the
// event list does not wake the flip-flop at the opposite edge.
`timescale 1ns / 1ns

module dff(input logic c, r, d, output logic q);
  always_ff @(posedge c or posedge r)
    if (r) q <= 0; else q <= d;
  specify
    (posedge c => (q +: d)) = 3;
    (posedge r => (q +: 1'b0)) = 4;
  endspecify
endmodule

module dffn(input logic c, rn, d, output logic q);
  always_ff @(negedge c or negedge rn)
    if (!rn) q <= 0; else q <= d;
  specify
    (negedge c => (q +: d)) = 3;
    (negedge rn => (q +: 1'b0)) = 4;
  endspecify
endmodule

module dffbit(input bit c, r, d, output bit q);
  always_ff @(posedge c or posedge r)
    if (r) q <= 0; else q <= d;
  specify
    (posedge c => (q +: d)) = 3;
    (posedge r => (q +: 1'b0)) = 4;
  endspecify
endmodule

module dffen(input logic c, r, d, en, output logic q);
  always_ff @(posedge c iff en or posedge r)
    if (r) q <= 0; else q <= d;
  specify
    if (d) (posedge c => (q +: d)) = 3;
    if (!d) (posedge c => (q +: d)) = 2;
    (posedge r => (q +: 1'b0)) = 4;
  endspecify
endmodule

module specify_edge_procedural_event_list_repeats;
  logic c = 0, r = 0, d = 1, en = 1;
  bit cb, rb, db;
  wire p, n, e;
  wire b;
  dff dp(c, r, d, p);
  dffn dn(~c, ~r, d, n);
  dffbit di(cb, rb, db, b);
  dffen de(c, r, d, en, e);
  assign cb = c, rb = r, db = d;
  always @(p) $display("p %0d %b", $time, p);
  always @(n) $display("n %0d %b", $time, n);
  always @(b) $display("b %0d %b", $time, b);
  always @(e) $display("e %0d %b", $time, e);
  always #5 c = ~c;
  initial begin
    #20 d = 0;
    #20 d = 1;
    #20 r = 1;
    #3 r = 0;
    #17 r = 1;
    #2 en = 0;
    #18 r = 0;
    #20 en = 1;
    #20 $finish;
  end
endmodule

// CHECK: p 8 1
// CHECK-NEXT: n 8 1
// CHECK-NEXT: b 8 1
// CHECK-NEXT: e 8 1
// CHECK-NEXT: e 27 0
// CHECK-NEXT: p 28 0
// CHECK-NEXT: n 28 0
// CHECK-NEXT: b 28 0
// CHECK-NEXT: p 48 1
// CHECK-NEXT: n 48 1
// CHECK-NEXT: b 48 1
// CHECK-NEXT: e 48 1
// CHECK-NEXT: p 64 0
// CHECK-NEXT: n 64 0
// CHECK-NEXT: b 64 0
// CHECK-NEXT: e 64 0
// CHECK-NEXT: p 68 1
// CHECK-NEXT: n 68 1
// CHECK-NEXT: b 68 1
// CHECK-NEXT: e 68 1
// CHECK-NEXT: p 84 0
// CHECK-NEXT: n 84 0
// CHECK-NEXT: b 84 0
// CHECK-NEXT: e 84 0
// CHECK-NEXT: p 108 1
// CHECK-NEXT: n 108 1
// CHECK-NEXT: b 108 1
// CHECK-NEXT: e 128 1
