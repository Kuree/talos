// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 4.4.2.9, 21.2.3: a design whose clock loop shares the time
// queue with the runtime runs a $monitor. The end of the time step that changes
// an argument displays it, not a later one.
module top;
  logic clk = 0;
  logic [3:0] a = 0;
  always #1 clk = ~clk;
  always_ff @(posedge clk) a <= a + 1;
  initial begin
    $monitor("M %0t %b", $time, a[2]);
    #10 $monitoroff;
    #6 $monitoron;
    #8 $finish(0);
  end
endmodule

// CHECK: M 0 0
// CHECK-NEXT: M 7 1
// CHECK-NEXT: M 16 0
// CHECK-NEXT: M 23 1
// CHECK-NOT: M
