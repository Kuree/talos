// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// An inout port and the net it connects to are one net (IEEE 1800-2023
// 23.3.3.7). Flip-flops and a clocking block behind such ports see every edge
// of the clock, where native code woke none of them.
module inner(inout wire clk);
  int falls = 0;
  always_ff @(negedge clk) if ($time) falls <= falls + 1;
endmodule
module outer(inout wire clk);
  int rises = 0;
  always_ff @(posedge clk) if ($time) rises <= rises + 1;
  inner nested(clk);
endmodule
// A second driver of the clock behind the port.
module pull(inout wire clk, input logic enable);
  int rises = 0;
  assign clk = enable ? 1'b1 : 1'bz;
  always_ff @(posedge clk) if ($time) rises <= rises + 1;
endmodule
interface bus(inout wire clk);
  logic [7:0] data = 0;
  clocking cb @(posedge clk);
    output data;
  endclocking
endinterface

module top;
  logic clk = 1, enable = 0;
  wire first = clk, second = clk, third = clk;
  int cycles = 0;
  outer flops(first);
  pull driven(second, enable);
  bus b(third);

  always #5 clk = ~clk;
  always_ff @(posedge clk) cycles <= cycles + 1;
  always @(b.data) $display("%0t data %0d", $time, b.data);
  initial begin
    #1 @(b.cb);
    b.cb.data <= 1;
    #7 enable = 1;
    #10 enable = 0;
  end
  // CHECK: 10 data 1
  // CHECK-NEXT: cycles 10 rises 10 falls 10 driven 11
  initial #101 begin
    $display("cycles %0d rises %0d falls %0d driven %0d", cycles, flops.rises,
             flops.nested.falls, driven.rises);
    $finish(0);
  end
endmodule
