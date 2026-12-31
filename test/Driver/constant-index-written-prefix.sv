// RUN: talos %s -o %t && %t | FileCheck %s

// The constant first select excludes only row 1 from always_comb (11.5.3).
module top;
  function bit [1:0] ix(int n);
    ix[1] = 0;
    ix[0] = n[0];
  endfunction
  bit [1:0][1:0] a;
  int j = 1;
  always_comb a[ix(1)][j] = a[0][0];
  initial begin
    #1 a[0][0] = 1;
    #1 $display("%b", a[1]);
    a[0][0] = 0;
    #1 $display("%b", a[1]);
  end
endmodule
// CHECK: 10
// CHECK-NEXT: 00
