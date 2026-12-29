// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.9.4, 9.4.2. Wait for the change of the value.
// The first clock tick samples zero. The next one samples 6.
// CHECK: change 6
// CHECK-NEXT: count 1
module top;
  bit clk;
  bit [3:0] value;
  int count;
  global clocking @(posedge clk); endclocking
  always #5 clk = !clk;
  always @($past_gclk(value)) begin
    count++;
    $display("change %0d", $past_gclk(value));
  end
  initial begin
    #7 value = 6;
    #30 $display("count %0d", count);
    $finish(0);
  end
endmodule
