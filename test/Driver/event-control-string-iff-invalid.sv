// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// The change of a string and the iff condition are not observed together yet
// (IEEE 1800-2023 9.4.2.3).

module top;
  class C;
    string s;
  endclass
  C c = new;
  bit enable;
  // CHECK: error: an event expression with a string value and an iff condition is not supported
  always @(c.s iff enable) $display("%s", c.s);
endmodule
