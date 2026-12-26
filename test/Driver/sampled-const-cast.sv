// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s

// IEEE 1800-2023 16.5.1: the sampled value of a const cast is the current value
// of its operand, that of x beside it the value before the time step.
module top;
  bit c, t;
  int x;
  always #5 c = !c;
  always @(posedge c) begin
    x++;
    t <= !t;
  end
  always @(t)
    $display("%0d %0d", $sampled(x), $sampled(const'(x)));
  assert property (@(t) const'(x) == x + 1) $display("pass");
  else $display("fail");
  initial #17 $finish(0);
endmodule

// CHECK: 0 1
// CHECK-NEXT: pass
// CHECK-NEXT: 1 2
// CHECK-NEXT: pass
// CHECK-NOT: fail
