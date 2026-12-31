// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// The bounds of a net can be negative, and an index can be an unsigned number
// of any width. Both are compared as numbers, so a large unsigned index selects
// nothing where a negative one would select an element (IEEE 1800-2023 7.4.5,
// 7.4.6, 11.5.1, 21.2.1.4, D.2).
// CHECK: %v We1 StX StX We0
// CHECK-NEXT: vector We1 We0 StX StX
// CHECK-NEXT: count 0 0 0 0 0 0
// CHECK-NEXT: count 1 0 2 1 1 0
// CHECK-NEXT: count 0 0 0 0 0 0
// CHECK-NEXT: count 0 0 0 0 0 0
// CHECK-NEXT: count 0 0 0 0 0 0
// CHECK-NEXT: strobe StX StX We1
module top;
  wire [-4:-1] n[-2:0];
  assign (weak0, weak1) n[-2] = 4'b1001, n[-1] = 4'b1010, n[0] = 4'b0110;
  wire [-1:-2] w;
  assign (weak0, weak1) w = 2'b10;
  wire a[-1:1][2:1];
  assign a[0][2] = 0, a[0][2] = 1;
  int i = -2, j = -4, k = -1;
  bit [63:0] big = 64'hffff_ffff_ffff_fffe;
  int r, f, t, z, o, x;
  task automatic count(int first, int second);
    r = $countdrivers(a[first][second], f, t, z, o, x);
    $display("count %0d %0d %0d %0d %0d %0d", r, f, t, z, o, x);
  endtask
  initial begin
    #1 $display("%%v %v %v %v %v", n[i][j], n[i-1][j], n[i][k+1], n[k][k]);
    $display("vector %v %v %v %v", w[k], w[i], w[i-1], w[big]);
    count(-2, 2);
    count(0, 2);
    count(0, 4);
    count(3, 3);
    r = $countdrivers(a[big+1][2], f, t, z, o, x);
    $display("count %0d %0d %0d %0d %0d %0d", r, f, t, z, o, x);
    $strobe("strobe %v %v %v", n[big][k], n[i][big], n[i][k]);
  end
endmodule
