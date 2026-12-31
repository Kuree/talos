// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Cancel one bit of a common delivery. An on-detect X still has a
// recovery date when the two scheduled times tie (Figure 30-9).
module dut(input wire [1:0] a, output logic [1:0] y=0, output logic z=0, t=0);
  always @(a) if ($time) y <= a;
  always @(a[0]) if ($time) begin z = a[0]; t = a[0]; end
  specify
    pulsestyle_ondetect z;
    showcancelled z;
    (a => y) = 7;
    (a[0] => z) = (7,6);
    (a[0] => t) = (7,6);
    specparam PATHPULSE$a$t = (0,4);
  endspecify
endmodule

module top;
  bit [1:0] a;
  wire [1:0] y;
  wire z,t;
  dut u(a,y,z,t);
  initial begin
    #5 a=3;
    #1 a=2;
    #1 $display("%b %b", y, z);
    #5 $strobe("%b %b", y, z);
    // The on-event X at the common date has already recovered.
    #1 $display("%b",t);
    #2 a=3;
    #8 $display("%b",t);
  end
endmodule

// CHECK: 00 x
// CHECK-NEXT: 10 0
// CHECK-NEXT: 0
// CHECK-NEXT: 1
