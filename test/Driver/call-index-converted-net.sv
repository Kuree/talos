// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// The slice reads only b.d[2] and a.d[0], after the member conversion
// from four to two states (7.2.1, 11.5.3).
module top;
  typedef struct packed {logic tag; bit [2:0] d;} word;
  bit [3:0] x, z;
  wire word a=x, b=z;
  function int ix(int n); return n; endfunction
  int hits;
  bit [1:0] y;
  always_comb begin
    y = {a.d,b.d}[ix(2)+:2];
    if ($time) ++hits;
  end
  initial begin
    #1 x[2]=1; #1 z[2]=1; #1 x[0]=1; #1 z[0]=1;
    #1 $display("%b %0d",y,hits);
    // CHECK: 11 2
  end
endmodule
