// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t 2> %t.log
// RUN: FileCheck %s --check-prefix=PLAN < %t.log
// RUN: %t | FileCheck %s
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A guarded port read (IEEE 1800-2023 10.6.2) leaves a runtime call in the two
// generated bodies. Every variable is two-state (6.11.2), so that the two-state
// copy of a body, which the check rejects, stands for its source. The second
// plan finds the source by the copy's name.
// PLAN: note: eval call closure check failed; replanning with runtime checkpoints
// PLAN: talos eval executor inventory: tier1={{[1-9][0-9]*}} tier2=0 runtime_checkpoints=2
// PLAN-NOT: compiling again with the generic scheduler

// CHECK: q=5 edges=1
// CHECK: q=8 edges=2
// CHECK: forced source=8 q=10
// CHECK: released q=8 edges=4
module leaf(input var bit clk, input var bit [3:0] d, output var bit [3:0] q);
  int edges = 0;
  always_ff @(posedge clk) begin
    q <= d;
    edges <= edges + 1;
  end
endmodule

module middle(input var bit clk, input var bit [3:0] d,
              output var bit [3:0] q);
  leaf inner(clk, d, q);
endmodule

module top;
  bit clk = 0;
  bit [3:0] data[2] = '{1, 5};
  bit [3:0] result[2];
  middle dut(clk, data[1], result[0]);
  always #5 clk = ~clk;
  initial begin
    #6 $display("q=%0d edges=%0d", result[0], dut.inner.edges);
    data[1] = 8;
    #10 $display("q=%0d edges=%0d", result[0], dut.inner.edges);
    force dut.d = 10;
    #10 $display("forced source=%0d q=%0d", data[1], result[0]);
    release dut.d;
    #10 $display("released q=%0d edges=%0d", result[0], dut.inner.edges);
    $finish;
  end
endmodule
