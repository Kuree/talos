// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two
// RUN: %t.two | FileCheck %s

// A trireg inside a module drives an output with its charge once its driver
// lets go (IEEE 1800-2023 6.6.4, 28.15.2, 30.6). The value stays, so the path
// does not delay this change of the strength (28.12, 30.5.1). A pull outside of
// the module is stronger than the charge: the switch conducts both ways, so the
// pull discharges the trireg at 40, and the output follows after the path delay.
// CHECK: 23 St0 St0 St0
// CHECK-NEXT: 30 St1 St1 St1
// CHECK-NEXT: 41 La1 La1 St1
// CHECK-NEXT: inside 0
// CHECK-NEXT: 45 La1 La1 Pu0
// CHECK-NEXT: 70 La1 La1 Pu0
`timescale 1ns/1ns
module cell_ (input wire a, e, inout wire y);
  trireg (large) s;
  assign s = e ? a : 1'bz;
  tran (y, s);
  specify (a, e *> y) = 4; endspecify
endmodule
module top;
  logic a = 0, e = 1;
  wire y, pulled;
  pulldown (pulled);
  cell_ u (a, e, y);
  cell_ p (a, e, pulled);
  initial begin
    #23 $display("%0d %v %v %v", $time, u.s, y, pulled);
    a = 1;
    #7 $display("%0d %v %v %v", $time, u.s, y, pulled);
    #10 e = 0;
    #1 $display("%0d %v %v %v", $time, u.s, y, pulled);
    $display("inside %b", p.s);
    #4 $display("%0d %v %v %v", $time, u.s, y, pulled);
    #5 a = 0;
    #20 $display("%0d %v %v %v", $time, u.s, y, pulled);
    $finish(0);
  end
endmodule
