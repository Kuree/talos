// RUN: talos %s -o %t && %t | FileCheck %s

// The initializer reads the value assigned on entry to the loop.
// A change to bit zero cannot run this block (11.5.3).
module top;
  function int ix(int n);
    int s;
    for (int k = 0; k < 1; k++) s = n;
    begin
      automatic int t = s;
      return t;
    end
  endfunction
  bit [1:0] d;
  bit y;
  int runs;
  always_comb begin
    y = d[ix(1)];
    ++runs;
  end
  initial begin
    #1 d[0] = 1;
    #1 $display("%b %0d", y, runs);
    d[1] = 1;
    #1 $display("%b %0d", y, runs);
  end
endmodule
// CHECK: 0 1
// CHECK-NEXT: 1 2
