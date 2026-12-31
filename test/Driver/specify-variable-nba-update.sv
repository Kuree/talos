// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Choose the most recent source at the update (4.9.4, 30.5.3).
// The flag wakes a blocking writer after the first NBA iteration.
module dut(input wire a, b, output logic y=0, z=0, q=0);
  bit flag;
  always @(posedge a) begin
    y <= #4 1;
    z <= 0;
    flag <= 1;
    q <= #5 1;
    q <= #12 0;
    q <= #13 1;
  end
  always @(posedge flag) #0 z = 1;
  specify
    (posedge a => (y:a)) = 7;
    (posedge b => (y:b)) = 11;
    (a => z) = 6;
    (a => q) = 2;
  endspecify
endmodule

module top;
  bit a,b;
  wire y,z,q;
  dut u(a,b,y,z,q);
  initial begin
    #20 a=1;
    #2 b=1;
    #3 $strobe("%b%b%b",y,z,q);
    #1 $strobe("%b%b%b",y,z,q);
    #6 $strobe("%b%b%b",y,z,q);
    #1 $strobe("%b%b%b",y,z,q);
  end
endmodule

// CHECK: 001
// CHECK-NEXT: 011
// CHECK-NEXT: 010
// CHECK-NEXT: 111
