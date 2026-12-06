// RUN: talos -O1 --native-scheduler=generic %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// The clocking event follows input sampling in Observed, and its waiters
// run in the following Active iteration (IEEE 1800-2023 14.10, 14.13,
// lrm-2023.txt:23310-23329, 23484-23499). Both parts of the iff qualifier
// are evaluated at that event (9.4.2.3, lines 14964-14967).
// CHECK: mixed=2 sampled=2

module top;
  bit clk, x;
  int mixed = 0, sampled = 0;
  clocking cb @(posedge clk);
    input #0 x;
  endclocking
  always #5 clk = ~clk;
`ifndef REVERSE
  always @(cb) x = ~x;
`endif
  always @(cb iff cb.x && x) mixed++;
  always @(cb iff cb.x) sampled++;
`ifdef REVERSE
  always @(cb) x = ~x;
`endif
  initial begin
    #36;
    $display("mixed=%0d sampled=%0d", mixed, sampled);
    $finish;
  end
endmodule
