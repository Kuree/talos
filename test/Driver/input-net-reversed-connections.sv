// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// Collapsing a.p with b.p leaves two descriptions of the same bit pairs
// (23.3.3.7). A force on either end affects both.
module leaf(input wire [1:0] p);
endmodule

module top;
  leaf a(b.p);
  leaf b({c.p[0], c.p[1]});
  leaf c({a.p[0], a.p[1]});
  assign c.p = 2'b10;
  initial begin
    #1 $display("%b %b %b", a.p, b.p, c.p);
    force c.p = 2'b01;
    #1 $display("%b %b %b", a.p, b.p, c.p);
    release c.p;
    #1 $display("%b %b %b", a.p, b.p, c.p);
  end
endmodule

// CHECK: 01 01 10
// CHECK-NEXT: 10 10 01
// CHECK-NEXT: 01 01 10
