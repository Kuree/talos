// RUN: talos %s -o %t && %t | FileCheck %s

// Both bits of the result are assigned on every call (13.4.1).
module top;
  bit d;
  int k = 2;
  function bit [1:0] lag(int n);
    lag[1] = n[1];
    lag[0] = n[0];
  endfunction
  wire src = d, y;
  nmos #(lag(k)) g(y, src, 1'b1);
  initial begin
    #5 d = 1;
    #3 k = 3;
    #2 d = 0;
    #4;
  end
  always @(y) if ($time >= 5) $display("%0d %b", $time, y);
endmodule
// CHECK: 7 1
// CHECK-NEXT: 13 0
