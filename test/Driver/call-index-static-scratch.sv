// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// The whole static local is assigned before use on both paths (13.4.2).
// The constant index limits the wait to bit zero (11.5.3).
module top;
  function int ix(int n);
    int t;
    if (n) t = 1;
    else t = 0;
    return t;
  endfunction
  bit [1:0] d;
  bit y;
  int hits;
  always_comb begin
    y = d[ix(0)];
    ++hits;
  end
  initial begin
    #1 d[1] = 1;
    #1 d[0] = 1;
    #1 $display("%b %0d", y, hits);
    // CHECK: 1 2
  end
endmodule
