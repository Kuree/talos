// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 4.4.2.1, 16.5.1: the exclusive generated clock loop keeps
// the Preponed sampled snapshot before each clock edge.
module top;
  bit clk;
  int now, seen;
  always #5 clk = ~clk;
  always @(posedge clk) now = now + 1;
  always @(posedge clk) seen <= $sampled(now);
  initial begin
    #47;
    $display("now %0d seen %0d", now, seen);
    $finish(0);
  end
endmodule

// CHECK: now 5 seen 4
