// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// The initializer overwrites the static argument before the return (13.4.2).
// Even through another function, the index ends the static prefix (11.5.3).
module top;
  function int ix(int n);
    automatic int t = n ? ix(0) : 0;
    return n;
  endfunction
  function automatic int pick();
    return ix(1);
  endfunction

  bit [1:0] d;
  bit y;
  int hits;
  always_comb begin
    y = d[pick()];
    ++hits;
  end
  initial begin
    #1 d[1] = 1;
    #1 $display("%b %0d", y, hits);
    d[pick()] = 1;
    #1 $display("%b %0d %b", y, hits, d);
    // CHECK: 0 2
    // CHECK-NEXT: 1 3 11
  end
endmodule
