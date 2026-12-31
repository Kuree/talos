// RUN: talos -O0 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// With two states, a driver that gives z releases a shared net after its
// turn-off delay, or after the delay of its module path (IEEE 1800-2023
// 10.3.3, 28.16, 30.5.1).

`timescale 1ns/1ns
module Path(input logic en, input logic [3:0] d, output wire [3:0] o);
  assign o = en ? d : 'z;
  specify
    (en, d *> o) = (3, 4, 5);
  endspecify
endmodule

module top;
  logic e1, e2;
  logic [3:0] d1, d2;
  wire [3:0] vector, path;
  wire [3:0] #2 net;
  wire [3:0] split;
  tri1 [3:0] up;

  assign #(2, 3, 4) vector = e1 ? d1 : 'z;
  assign #(2, 3, 4) vector = e2 ? d2 : 'z;
  assign net = e1 ? d1 : 'z;
  assign net = e2 ? d2 : 'z;
  assign #2 {split[1:0], split[3:2]} = e1 ? d1 : 'z;
  assign split = e2 ? d2 : 'z;
  assign #3 up = e1 ? d1 : 'z;
  Path p1(e1, d1, path);
  Path p2(e2, d2, path);

  initial begin
    {e1, e2} = 0; d1 = 4'b0101; d2 = 4'b0011;
    #20 $monitor("%0t: %b %b %b %b %b", $time, vector, net, split, up, path);
    #0 e1 = 1;
    #20 d1 = 4'b0000;
    #20 e1 = 0;
    #20 e2 = 1;
    #20 $finish;
  end
endmodule

// CHECK: 20: 0000 0000 0000 1111 0000
// CHECK-NEXT: 22: 0101 0101 0101 1111 0000
// CHECK-NEXT: 23: 0101 0101 0101 0101 0101
// CHECK-NEXT: 42: 0101 0000 0000 0101 0101
// CHECK-NEXT: 43: 0000 0000 0000 0000 0101
// CHECK-NEXT: 44: 0000 0000 0000 0000 0000
// CHECK-NEXT: 63: 0000 0000 0000 1111 0000
// CHECK-NEXT: 80: 0000 0000 0011 1111 0000
// CHECK-NEXT: 82: 0011 0011 0011 1111 0000
// CHECK-NEXT: 83: 0011 0011 0011 1111 0011
