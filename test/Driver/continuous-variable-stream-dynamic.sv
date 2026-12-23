// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// The range of the stream selects its elements when the value is assigned (IEEE
// 1800-2023 10.3.3, 11.4.14.4).
module top;
  int k = 1;
  logic [3:0] q[0:2];
  logic tag;
  assign #4 {>>{tag, q with [k+:2]}} = 9'h15a;
  initial begin
    #1 $display("%b %h%h%h", tag, q[0], q[1], q[2]);
    #4 $display("%b %h%h%h", tag, q[0], q[1], q[2]);
  end
endmodule
// CHECK: x xxx
// CHECK-NEXT: 1 x5a
