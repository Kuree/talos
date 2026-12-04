// RUN: timeout 600 talos -O3 --vpi=full --mlir-timing %s -o %t 2> %t.plan
// RUN: timeout 300 %t | FileCheck %s --match-full-lines
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan

module dut(input var bit clk, input wire rst_n, input var bit ack);
  timeunit 1ns; timeprecision 1ns;
  assert property (@(posedge clk) disable iff (!rst_n) 1'b1 |=> ack)
    $display("assertion passed at %0d", $time);
    else $display("assertion failed at %0d", $time);
endmodule

module tb;
  timeunit 1ns; timeprecision 1ns;
  bit clk, rst_n, ack;
  int count;
  int data [8];
  dut checked(clk, rst_n, ack);

  always #5 clk = !clk;
  for (genvar i = 0; i < 8; ++i) begin
    always_ff @(posedge clk)
      data[i] <= (data[i] * 3 + i + 1) ^ (data[i] >> 4);
  end
  always_ff @(posedge clk) count <= count + 1;

  initial begin
    #10 rst_n = 1;
    // Cancel the attempt from time 15 with a pulse between clock edges.
    #7 rst_n = 0;
    #1 rst_n = 1;
    #12 ack = 1;
    #10 ack = 0;
    #10 rst_n = 0;
    #10 $display("finished at %0d count=%0d data=%0d", $time, count, data[7]);
    $finish;
  end
endmodule

// CHECK-NOT: assertion {{.*}}
// CHECK: assertion passed at 35
// CHECK-NEXT: assertion failed at 45
// CHECK-NEXT: finished at 60 count=6 data=2977
// PLAN: talos eval runtime-calendar eligibility: {{.*}} observers=1 {{.*}} eligible=1
