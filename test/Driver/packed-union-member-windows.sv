// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The byte covers the whole array. Watching it as a byte of bits
// ignores 0 -> X -> Z. A four-state read of bit zero in the other
// process must still see both changes (7.3.1, 9.2.2.2.1).
// CHECK: 1 3
module top;
  typedef union packed { bit [7:0] b; logic [7:0] l; } U;
  U a[1];
  bit armed, first, second;
  int x, y;
  always_comb begin
    first = 0;
    if (a[0].b == 0) first = 1;
  end
  always_comb begin
    second = 0;
    if (!a[0].b[1] || a[0].l[0] === 0) second = 1;
  end
  always @(posedge first) if (armed) x++;
  always @(posedge second) if (armed) y++;
  initial begin
    #1 a[0].l = 0;
    #1 armed = 1;
    #1 a[0].l = 'x;
    #1 a[0].l = 'z;
    #1 a[0].l[1] = 1;
    #1 a[0].l[1] = 0;
    #1 $display("%0d %0d", x, y);
    $finish(0);
  end
endmodule
