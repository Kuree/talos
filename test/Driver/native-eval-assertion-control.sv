// RUN: talos -O3 --native-scheduler=eval --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe | FileCheck %s

// Off allows the attempt from the first edge to finish. Kill aborts the
// attempt from the third edge. On admits new attempts starting on the
// fifth edge (IEEE 1800-2023 20.11). The sibling stays enabled.
// PLAN: reason=runtime-state-access operation=simulation.assert.control
// PLAN: talos eval executor inventory: tier1=1 tier2=0 runtime_checkpoints=1
// CHECK: edges=8 hits=4 sibling=8
module top;
  bit clk;
  int edges, hits, sibling;
  always #5 clk = !clk;
  always @(posedge clk) edges <= edges + 1;
  a: assert property (@(posedge clk) 1'b1 |=> 1'b1) hits++;
  b: assert property (@(posedge clk) 1'b1) sibling++;
  initial begin
    @(negedge clk) $assertoff(0, a);
    @(negedge clk) $asserton(0, a);
    @(negedge clk) $assertkill(0, a);
    @(negedge clk) $asserton(0, a);
  end
  initial begin
    #82 $display("edges=%0d hits=%0d sibling=%0d", edges, hits, sibling);
    $finish(0);
  end
endmodule
