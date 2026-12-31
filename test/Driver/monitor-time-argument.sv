// RUN: talos -O3 %s -o %t
// RUN: %t > %t.out
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 21.2.3: the time causes no display where an argument is $time
// itself. An argument that is an expression with $time does when its value
// differs at the end of a time step.
module top;
  logic clk = 0;
  logic [7:0] a = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) a <= a + 1;
  initial begin
    #2 $monitor("t=%0t q=%0d a=%0d", $time, $time / 4, a);
    #40 $finish;
  end
endmodule

// CHECK: t=2 q=0 a=0
// CHECK-NEXT: t=5 q=1 a=1
// CHECK-NEXT: t=10 q=2 a=1
// CHECK-NEXT: t=15 q=3 a=2
// CHECK-NEXT: t=20 q=5 a=2
// CHECK-NEXT: t=25 q=6 a=3
// CHECK-NEXT: t=30 q=7 a=3
// CHECK-NEXT: t=35 q=8 a=4
// CHECK-NEXT: t=40 q=10 a=4
// CHECK-NOT: t=
