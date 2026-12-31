// RUN: talos --two-state %s -o %t && %t | FileCheck %s
// RUN: talos %s -o %t && %t | FileCheck %s

// 7.8.4. A high Z in a parameter survives conversion to a packed
// structure, a union, or a wildcard key. Array methods also take keys.
module top;
  typedef struct packed { bit [63:0] pad; bit tag; } S;
  typedef union packed { logic [128:0] a, b; } U;
  int a[S], b[U], c[*], i[int];
  localparam logic [128:0] z = {1'bz, 128'b1};
  initial begin
    a[1] = 1;
    b[1] = 2;
    c[1] = 3;
    i[1] = 4;
    $display("%0d %0d %0d %0d", a[z], b[z], c[z], i.exists(4'b0x01));
    a[z] = 8;
    b[z] = 9;
    c[z] = 10;
    i.delete(4'b0x01);
    $display("%0d %0d %0d %0d", a[1], b[1], c[1], i[1]);
  end
endmodule
// CHECK: 0 0 0 0
// CHECK-NEXT: 1 2 3 4
