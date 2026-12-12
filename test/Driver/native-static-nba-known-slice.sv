// RUN: talos -O1 --vpi=off %s -o %t
// RUN: %t +delay=25 | FileCheck %s

// A known NBA into one bit must preserve its unknown neighbor. The X to 0
// update also wakes the negedge waiter (IEEE 1800-2023 9.4.2, line 14759).
module dut;
  bit clk;
  logic [1:0] head;
  int falls;

  // The first edge precedes the periodic clock handoff.
  always #5 clk = ~clk;
  initial #1 clk = 1;
  always @(posedge clk) head[0] <= 1'b0;
  always @(negedge head[0]) falls++;

  initial begin
    #3;
    $display("head=%b falls=%0d", head, falls);
    $finish;
  end
endmodule

module timer;
  int delay;
  initial if ($value$plusargs("delay=%d", delay))
    #(delay) $finish;
endmodule

// CHECK: head=x0 falls=1
