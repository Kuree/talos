// RUN: talos -O3 --two-state %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module dut(input var bit clk, input var bit rst_n, input var bit ack);
  assert property (@(posedge clk) disable iff (!rst_n) 1'b1 |=> ack)
    $display("pass %0t", $time); else $display("fail %0t", $time);
endmodule
module tb;
  bit clk, rst_n, ack;
  int data[8];
  for (genvar i = 0; i < 8; ++i)
    always_ff @(posedge clk) data[i] <= data[i] + i;
  int count;
  dut checked(clk, rst_n, ack);
  always #5 clk = !clk;
  always_ff @(posedge clk) count <= count + 1;
  initial begin
    #10 rst_n = 1;
    #20 ack = 1;
    #30 $display("count=%0d", count);
    $finish;
  end
endmodule

// CHECK: fail 25
// CHECK-NEXT: pass 35
// CHECK-NEXT: pass 45
// CHECK-NEXT: pass 55
// CHECK-NEXT: count=6
