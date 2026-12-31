// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// The first pair's limit applies to every pair, including b to z (30.7.1).
module dut(input wire a,b, output logic y=0,z=0);
  always @(a,b) if ($time) begin y=a|b; z=a|b; end
  specify
    (a,b *> y,z)=6;
    specparam PATHPULSE$a$y=2;
  endspecify
endmodule
module top;
  bit a,b;
  wire y,z;
  dut u(a,b,y,z);
  always @(y,z) if ($time) $display("%0d %b%b",$time,y,z);
  initial begin #5 b=1; #3 b=0; end
endmodule

// CHECK: 11 11
// CHECK-NEXT: 14 00
