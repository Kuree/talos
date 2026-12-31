// RUN: talos %s -o %t && %t | FileCheck %s

// The fixed array is nonempty and the else branch cannot read the prior
// result (12.7.3, 13.4.2). The read watches only bit 1.
module top;
  function int index_of(int n);
    int s, a[2];
    foreach (a[i]) s = n;
    if (1) return s;
    else return index_of;
  endfunction
  bit [1:0] d;
  bit y;
  int runs;
  always_comb begin
    y = d[index_of(1)];
    ++runs;
  end
  initial begin
    #1 d[0] = 1;
    #1 $display("%b %0d", y, runs);
  end
endmodule
// CHECK: 0 1
