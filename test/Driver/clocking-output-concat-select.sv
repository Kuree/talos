// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.3, 14.16. The index is evaluated once at the
// drive. Only the bits of the selected slice change at the clock.
// CHECK: 0 2
// CHECK-NEXT: 2 e 3
module top;
  bit clk;
  logic [3:0] a = 0, b = 0;
  int index = 2;
  always #5 clk = !clk;
  clocking cb @(posedge clk);
    output v = {a, b};
  endclocking
  initial begin
    cb.v[1] <= 1;
    #7 $display("%h %h", a, b);
    cb.v[index++ +: 4] <= 4'b1011;
    #10 $display("%h %h %0d", a, b, index);
    $finish(0);
  end
endmodule
