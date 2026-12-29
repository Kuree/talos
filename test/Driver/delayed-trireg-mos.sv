// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The MOS input is the stored charge until decay, then X (6.6.4, 28.7,
// 28.16.2). Reapplying a drive replaces the charge after the net delay.
module top;
  logic d = 1;
  trireg (large) #(3,3,12) node;
  trireg (large) #(3,3,12) other;
  wire y, tap, z;
  assign node = d;
  nmos (y, node, 1'b1);
  assign other = d;
  tran (tap, other);
  nmos (z, tap, 1'b1);

  initial begin
    #20 d = 1'bz;
    #4 $display("%b%b %b%b%b", node, y, other, tap, z);
    #9 $display("%b%b %b%b%b", node, y, other, tap, z);
    d = 0;
    #4 $display("%b%b %b%b%b", node, y, other, tap, z);
  end
endmodule
// CHECK: 11 111
// CHECK-NEXT: xx xxx
// CHECK-NEXT: 00 000
