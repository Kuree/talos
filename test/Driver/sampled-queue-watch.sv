// RUN: talos --std=1800-2023 -O3 --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: %t | FileCheck %s

// The runtime watches the queue element that the sampler reads. Both
// operands of the assertion must keep their Preponed values (16.5.1).
// PLAN: static fanout disabled: runtime watch needs conditional scheduling
// CHECK: 7

module top;
  bit c;
  int n, q[$], hits;
  always #1 c = !c;
  initial q = {1, 2};
  always @(posedge c) n <= n + 1;
  always @(negedge c) q[0] = n + 1;
  assert property (@(posedge c) q[0] == n + 1) hits++;
  initial begin
    #14 $display("%0d", hits);
    $finish(0);
  end
endmodule
