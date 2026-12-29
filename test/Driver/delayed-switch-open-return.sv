// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// An open return path leaves the large stored charge stronger than the
// weak 0 until decay (6.6.4, 28.7, 28.8, 28.12.1, 28.16.2). In the
// other channel a drive from the far end must never echo back to it.
module top;
  logic d = 1, reverse_drive = 1'bz;
  bit back;
  trireg (large) #(2,2,9) cap;
  wire tap;
  assign cap = d;
  nmos (tap, cap, 1);
  pulldown (weak0) (tap);
  tranif1 (cap, tap, back);

  wire #4 a;
  wire y;
  assign a = d;
  assign (pull0, pull1) y = reverse_drive;
  tran (a, y);

  initial begin
    #12 reverse_drive = 0;
    #1 d = 1'bz;
    #5 $display("%b%b %b%b", cap, tap, a, y);
    reverse_drive = 1'bz;
    #1 $display("%b%b %b%b", cap, tap, a, y);
    #5 $display("%b%b %b%b", cap, tap, a, y);
  end
endmodule

// CHECK: 11 00
// CHECK-NEXT: 11 0z
// CHECK-NEXT: xx zz
