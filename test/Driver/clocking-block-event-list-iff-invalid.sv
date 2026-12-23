// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// CHECK: error: an iff condition on a clocking block in an event list is not supported
module top;
  bit c, e, g;
  clocking cb @(posedge c); endclocking
  initial begin
    @(cb iff g or posedge e);
    $display("x");
  end
endmodule
