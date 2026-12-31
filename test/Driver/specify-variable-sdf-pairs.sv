// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o native && ./native | FileCheck %s
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o bytecode && ./bytecode | FileCheck %s

// Each full connection gives four port pairs (30.4.6). The same
// IOPATHs apply at startup and later in the simulation (32.4.1).
// CHECK: 8 10 10
// CHECK-NEXT: 13 11 11
// CHECK-NEXT: 28 10 10
// CHECK-NEXT: 31 00 00

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a,b,d, output logic y=0,z=0);
  always @(posedge a or posedge b) begin y=d; z=d; end
  specify
    (posedge a,b *> (y,z:d))=8;
  endspecify
endmodule
module top;
  bit a,b,d=1;
  wire [1:0] early,late;
  dut u(a,b,d,early[1],early[0]);
  dut v(a,b,d,late[1],late[0]);
  always @(early) if ($time) $strobe("%0d %b %b",$time,early,late);
  initial begin
    $sdf_annotate("pairs.sdf",u);
    #2 $sdf_annotate("pairs.sdf",v);
    #3 a=1;
    #15 d=0;
    #3 b=1;
  end
endmodule

//--- pairs.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3) (4)) (IOPATH b z (6) (5))))))
