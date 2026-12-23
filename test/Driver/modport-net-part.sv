// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 25.5.4: a modport expression may name a part of a net. A
// process waits for, reads and samples that part only, a continuous
// assignment, a clocking block or a port connection drives that part only.
typedef struct packed {
  logic a;
  logic [2:0] b;
} pair_t;

typedef struct {
  logic a;
  pair_t b;
} nest_t;

interface bus;
  wire [3:0] v;
  wire w[3];
  wire nest_t n;
  wire [3:0] late;
  modport driver(output .c(v[1]), .d(v[3:2]), .f(w[2]), .g(n.b.b[1]));
  modport user(
    input .c(v[1]), .d(v[3:2]), .f(w[2]), .g(n.b.b[1]), .whole(n.b),
    output .late(late[2:1]),
    inout .joined(late[3])
  );
endinterface

module source (bus.driver io, input logic [4:0] value);
  assign io.c = value[0], io.d = value[2:1];
  assign io.f = value[3];
  assign io.g = value[4];
endmodule

module pull (inout wire net);
  assign net = 1;
endmodule

module sink (bus.user io);
  pull connected(io.joined);
  clocking cb @(posedge io.c);
    input part = io.d;
    output #1 late = io.late;
  endclocking
  always_ff @(posedge io.c) $display("%0t c", $time);
  always @(io.d) $display("%0t d %b", $time, io.d);
  always @(negedge io.f) $display("%0t f", $time);
  always @(posedge io.g) $display("%0t g %b", $time, io.whole);
  always @(cb) begin
    $display("%0t cb %b", $time, cb.part);
    cb.late <= cb.part;
  end
  assert property (@(posedge io.c) io.d != 2'b10)
  else $display("%0t assert", $time);
endmodule

module top;
  logic [4:0] value = 0;
  bus io ();
  source from (io, value);
  sink to (io);
  always @(io.late) $display("%0t late %b", $time, io.late);
  initial begin
    #5 value = 5'b00011;
    #5 value = 5'b01100;
    #5 value = 5'b10101;
    #5 $display("%0t v %b w %b%b%b n %b", $time, io.v, io.w[0], io.w[1],
                io.w[2], io.n.b);
    $finish(0);
  end
endmodule

// CHECK-DAG: {{^}}5 c
// CHECK-DAG: {{^}}5 d 01
// CHECK-DAG: {{^}}5 cb 00
// CHECK: {{^}}6 late 100z
// CHECK-NEXT: {{^}}10 d 10
// CHECK-NOT: {{^10 }}
// CHECK-DAG: {{^}}15 c
// CHECK-DAG: {{^}}15 f
// CHECK-DAG: {{^}}15 g zz1z
// CHECK-DAG: {{^}}15 cb 10
// CHECK-DAG: {{^}}15 assert
// CHECK: {{^}}16 late 110z
// CHECK-NEXT: {{^}}20 v 101z w zz0 n zz1z
