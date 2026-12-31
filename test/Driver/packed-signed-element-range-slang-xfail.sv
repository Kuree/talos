// XFAIL: *
// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 7.4.1 and 7.4.5 require indexing the outer dimension of a
// signed packed array to keep the declared inner element range [19:3], so bit
// 4 and part-select 19:12 are in bounds.
module tb;
  typedef logic signed [2:0][19:3] a_t;
  a_t a;
  int i = 1;
  initial begin
    a = '1;
    a[1] = 17'h5;
    a[i][4] = 1;
    $display("%h %h", a, a[1][19:12]);
    // CHECK: 7fffc000fffff 00
  end
endmodule
