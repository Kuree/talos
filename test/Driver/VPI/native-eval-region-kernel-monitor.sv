// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 --native-scheduler=eval %s -o %t.sim
// RUN: %t.sim | FileCheck %s

// Under full VPI the two gates keep plain drives and fuse into one region
// kernel, whose drives change nets that $monitor watches (IEEE 1800-2023
// 21.2.3). The kernel runs at a runtime checkpoint, which publishes the
// changes, and the result matches the bytecode tier.
// CHECK: 0 a=0 mid=1 y=0
// CHECK-NEXT: 10 a=1 mid=0 y=1
// CHECK-NOT: a=

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire mid, y;
  not first(mid, a);
  not second(y, mid);
  initial $monitor("%0t a=%b mid=%b y=%b", $time, a, mid, y);
  initial begin
    #10 a = 1;
    #20 $finish;
  end
endmodule
