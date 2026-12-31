// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Elements correspond left to right on assignment and argument passing,
// including equivalent element types with different bounds (6.22.2, 7.6).
module top;
  int a[4:3], b[2], d[] = '{1, 2}, q[$] = {3, 4};
  bit [7:0] bytes_q[$] = {8'h12, 8'h34};
  bit [1:0][0:3] bytes_fixed[2];
  int rows[$][0:1] = '{'{1, 2}, '{3, 4}}, matrix[2][3:2];
  task automatic copy(output int v[$]); v = q; endtask
  task automatic bump(inout int v[2]); v[1]++; endtask
  function automatic void give(output int v[]); v = d; endfunction
  initial begin
    #1 copy(a);
    bump(d);
    give(b);
    $display("calls %0d %0d %0d %0d", a[4], a[3], b[0], b[1]);
    a <= d;
    d[1] = 9;
    bytes_fixed = bytes_q;
    matrix = rows;
    #1 $display("arrays %0d %0d %h %h %0d %0d", a[4], a[3],
                bytes_fixed[0], bytes_fixed[1], matrix[0][3], matrix[1][2]);
  end
  // CHECK: calls 3 4 1 3
  // CHECK-NEXT: arrays 1 3 12 34 1 4
endmodule
