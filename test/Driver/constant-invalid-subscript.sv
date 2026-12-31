// RUN: talos --two-state %s -o %t && %t | FileCheck %s

// 7.4.5, 11.5.1. No element is selected, even if the data is two-state.
module top;
  bit [1:0] p = 1;
  int a[1] = '{1}, d[] = '{1}, q[$] = '{1};
  function automatic logic ix();
    $write("I");
    return 1'bx;
  endfunction
  initial begin
    $display("%b %0d %0d %0d", p[ix()], a[1'bz], d[ix()], q[ix()]);
    $display("%p %p", q[1'bx:0], q[0:1'bz]);
    p[ix()] = 0;
    a[1'bz] = 0;
    d[ix()] = 0;
    q[ix()] = 0;
    $display("%b %0d %0d %0d", p, a[0], d[0], q[0]);
  end
endmodule
// CHECK: III0 0 0 0
// CHECK-NEXT: '{} '{}
// CHECK-NEXT: III01 1 1 1
