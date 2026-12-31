// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen
// RUN: %t.gen | FileCheck %s

// Parallel branches with different net resolution rules are not equal and must
// not be collapsed together when reducing switch route records
// (IEEE 1800-2023 28.7, 28.12.1, 28.12.4, 30.5.3).
// CHECK: 23 x=x y=0 p=x q=1
// CHECK-NEXT: 27 x=x y=x p=x q=x
// CHECK-NEXT: 30 x=x y=x p=x q=x
// CHECK-NEXT: 43 x=0 y=x p=1 q=x
// CHECK-NEXT: 47 x=0 y=0 p=1 q=1
// CHECK-NOT: {{[0-9]}}

`timescale 1ns/1ns
module wired_and(input wire a, output wire y);
  wand w;
  assign w = 1'b0;
  assign w = a;
  nmos (y, w, 1'b1);
  specify (a => y) = 3; endspecify
endmodule
module wired_or(input wire a, output wire y);
  wor w;
  assign w = 1'b1;
  assign w = a;
  nmos (y, w, 1'b1);
  specify (a => y) = 3; endspecify
endmodule
module plain(input wire a, input wire fixed, output wire y);
  wire w;
  assign w = fixed;
  assign w = a;
  nmos (y, w, 1'b1);
  specify (a => y) = 3; endspecify
endmodule
module last(input wire i, output wire y);
  nmos (y, i, 1'b1);
  specify (i => y) = 4; endspecify
endmodule
module top;
  logic a = 1'b0, b = 1'b1;
  wire x, y, p, q;
  wired_and u0(a, x);
  wired_and u1(a, x);
  plain u2(a, 1'b0, x);
  last u3(x, y);

  wired_or v0(b, p);
  wired_or v1(b, p);
  plain v2(b, 1'b1, p);
  last v3(p, q);

  always @(x, y, p, q) if ($time > 10)
    $strobe("%0d x=%b y=%b p=%b q=%b", $time, x, y, p, q);
  initial begin
    #20 a = 1'b1; b = 1'b0;
    #10 $strobe("30 x=%b y=%b p=%b q=%b", x, y, p, q);
    #10 a = 1'b0; b = 1'b1;
    #20 $finish(0);
  end
endmodule
