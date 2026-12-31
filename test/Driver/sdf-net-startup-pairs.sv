// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o native && ./native | FileCheck %s
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o bc && ./bc | FileCheck %s

// Annotate the four pairs of one full connection independently at
// startup. Clamp a negative increment result to zero (30.4.6, 30.5.1,
// 32.4.1, 32.6).
// CHECK: 20 10
// CHECK-NEXT: 28 11
// CHECK-NEXT: 45 10
// CHECK-NEXT: 48 00

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a,b, output wire y,z);
  assign y = a ^ b;
  assign z = a ^ b;
  specify (a,b *> y,z) = 8; endspecify
endmodule
module top;
  bit a,b;
  wire y,z;
  dut u(a,b,y,z);
  always @(y,z) if ($time>10) $display("%0d %b%b",$time,y,z);
  initial begin
    $sdf_annotate("pairs.sdf",u);
    #20 a=1;
    #20 b=1;
  end
endmodule

//--- pairs.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3)) (IOPATH b z (5)))
           (INCREMENT (IOPATH a y (-4))))))
