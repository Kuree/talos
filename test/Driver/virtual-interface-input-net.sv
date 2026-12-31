// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// The same handle selects an input driven by a variable and then an input
// connected to a weak driver. Both must remain accessible (25.9).
interface bus(input logic p);
  modport view(input p);
endinterface

module top;
  logic a = 1, drive = 0;
  wire b;
  assign (weak1, weak0) b = drive;
  bus x(a), y(b);
  virtual bus.view h;
  initial begin
    h = x;
    #1 $display("x %b", h.p);
    h = y;
    $display("y %b", h.p);
    @(posedge h.p) $display("rise %0t", $time);
  end
  initial #2 drive = 1;
endmodule

// CHECK: x 1
// CHECK-NEXT: y 0
// CHECK-NEXT: rise 2
