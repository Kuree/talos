// RUN: talos -O3 --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=MERGE
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two
// RUN: %t.two | FileCheck %s --check-prefix=TWO

// Both 01 -> 10 and XX -> ZZ have an intermediate value in either
// order of the two drivers (4.9.1). It cancels the pending attempt even
// though both endpoints leave it enabled (16.12).
// MERGE: talos coalesce-drivers: candidates=4 merged=4
// CHECK: 0 0 1 1
// TWO: 0 1 1 1
module top;
  bit clk, rose, fell;
  bit [1:0] count = 1;
  logic [1:0] symbols;
  wire [1:0] v, w;
  int f, g;
  for (genvar i = 0; i < 2; i++) begin
    assign v[i] = count[i];
    assign w[i] = symbols[i];
  end
  always #3 clk = !clk;
  always @(posedge v[1]) rose = 1;
  always @(negedge v[0]) fell = 1;
  assert property (@(posedge clk) disable iff (!(^v)) 1 |=> 0) else f++;
  assert property (@(posedge clk) disable iff (w[0] !== w[1]) 1 |=> 0) else g++;
  initial begin
    #5 count++;
    symbols = 'z;
    #6 $display("%0d %0d %b %b", f, g, rose, fell);
    $finish(0);
  end
endmodule
