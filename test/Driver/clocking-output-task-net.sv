// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.16, 13.3: a task drives a net through a clocking output
// for the process that calls it, which reads the net itself and does not
// drive it outside the task. The drive matures at the next clocking event.

module top;
  bit clk;
  wire [3:0] q;
  default clocking cb @(posedge clk);
    output q;
  endclocking
  always #5 clk = ~clk;
  task automatic drive(input int k);
    cb.q <= 4'(k);
  endtask
  initial begin
    ##1;
    drive(2);
    @(q) $display("%0t q=%b", $time, q);
    ##2;
    drive(5);
    @(q) $display("%0t q=%b", $time, q);
    $finish;
  end
endmodule

// CHECK: 5 q=0010
// CHECK-NEXT: 25 q=0101
