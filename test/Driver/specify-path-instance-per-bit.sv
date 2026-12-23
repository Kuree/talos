// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A module path delays the bits of its output that instances in the module
// drive through a connection to part of it, or from a variable port, where the
// compiler refused it. Each path delays its own bits (IEEE 1800-2023 23.3.3.2,
// 30.4.1, 30.5.3).
module inv(input a, output y);
  assign y = ~a;
endmodule
module inv2(input [1:0] a, output logic [1:0] y);
  assign y = ~a;
endmodule
module and2(input a, b, output y);
  and (y, a, b);
endmodule
module flop(input c, d, output reg q);
  always @(posedge c) q <= d;
endmodule

module bits(input a, b, output [1:0] y);
  wire w;
  inv first(a, y[0]);
  inv second(b, w);
  inv third(w, y[1]);
  specify
    (a => y[0]) = 2;
    (b => y[1]) = (4, 6);
  endspecify
endmodule
// The bits of the instance in the opposite order.
module swapped(input [1:0] a, output [1:0] y);
  inv2 child(a, {y[0], y[1]});
  specify
    (a *> y[1]) = 5;
    (a *> y[0]) = 7;
  endspecify
endmodule
// Each instance reads one bit of an input: the transition of the other one
// neither delays its output nor hides which path is active.
module array(input [1:0] a, input en, output [1:0] y);
  and2 child[1:0](a, en, y);
  specify
    (a *> y) = 2;
    (en *> y) = 5;
  endspecify
endmodule
module flops(input c, input [1:0] d, output [1:0] q);
  flop first(c, d[0], q[0]);
  flop second(c, d[1], q[1]);
  specify
    (posedge c => (q[0] +: d[0])) = 3;
    (posedge c => (q[1] +: d[1])) = 5;
  endspecify
endmodule
// The port connection converts the enumeration, whose constants are no inputs.
typedef enum logic [1:0] {A, B, C, D} state_t;
module encoder(input a, output state_t y);
  assign y = a ? C : B;
endmodule
module converted(input a, output [1:0] y);
  encoder child(a, y);
  specify (a *> y) = 1; endspecify
endmodule

module top;
  reg a = 0, b = 0, c = 0;
  wire [1:0] y, s, r, q, e;
  bits u0(a, b, y);
  swapped u1({b, a}, s);
  array u2({b, a}, c, r);
  flops u3(c, {b, a}, q);
  converted u4(a, e);
  always @(y) $display("%0t y=%b", $time, y);
  always @(s) $display("%0t s=%b", $time, s);
  always @(r) $display("%0t r=%b", $time, r);
  always @(q) $display("%0t q=%b", $time, q);
  always @(e) $display("%0t e=%b", $time, e);
  initial begin
    #20 b = 1;
    #20 a = 1;
    #20 c = 1;
    #20 b = 0;
    #20 a = 0;
    #20 c = 0;
    #20 c = 1;
    #20 $finish(0);
  end
  // CHECK: 1 e=01
  // CHECK-NEXT: 2 y=x1
  // CHECK-NEXT: 2 r=00
  // CHECK-NEXT: 5 s=1x
  // CHECK-NEXT: 6 y=01
  // CHECK-NEXT: 7 s=11
  // CHECK-NEXT: 24 y=11
  // CHECK-NEXT: 27 s=10
  // CHECK-NEXT: 41 e=10
  // CHECK-NEXT: 42 y=10
  // CHECK-NEXT: 45 s=00
  // CHECK-NEXT: 63 q=x1
  // CHECK-NEXT: 65 r=11
  // CHECK-NEXT: 65 q=11
  // CHECK-NEXT: 82 r=01
  // CHECK-NEXT: 86 y=00
  // CHECK-NEXT: 87 s=01
  // CHECK-NEXT: 101 e=01
  // CHECK-NEXT: 102 y=01
  // CHECK-NEXT: 102 r=00
  // CHECK-NEXT: 105 s=11
  // CHECK-NEXT: 143 q=10
  // CHECK-NEXT: 145 q=00
endmodule
