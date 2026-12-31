// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// The cast converts X and Z to zero even though both nets have four
// states (6.11.2). Changing X to Z cannot trigger the event on p.
module leaf(input wire p);
  int changes;
  initial #1 forever @(p) changes++;
endmodule

module top;
  logic d = 0;
  wire n = d;
  leaf u(bit'(n));
  initial begin
    #2 d = 1;
    #1 $display("%b %0d", u.p, u.changes);
    d = 'x;
    #1 $display("%b %0d", u.p, u.changes);
    d = 'z;
    #1 $display("%b %0d", u.p, u.changes);
  end
endmodule

// CHECK: 1 1
// CHECK-NEXT: 0 2
// CHECK-NEXT: 0 2
