// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o native && ./native | FileCheck %s
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o bytecode && ./bytecode | FileCheck %s

// A flat IOPATH replaces both pulse limits. An explicit empty field
// preserves the corresponding limit (32.5, 32.7).
// CHECK: 11 0xx
// CHECK-NEXT: 14 000
// CHECK-NEXT: 26 111

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, output logic y=0, q=0, r=0);
  always @(a) if ($time) begin y=a; q=a; r=a; end
  specify
    showcancelled y;
    (a=>y)=2;
    (a=>q)=2;
    (a=>r)=2;
    specparam PATHPULSE$=(1,2);
  endspecify
endmodule
module top;
  bit a;
  wire y,q,r;
  dut u(a,y,q,r);
  initial begin
    #3 $sdf_annotate("limits.sdf",u);
    #2 a=1;
    #3 a=0;
    #3 $strobe("%0d %b%b%b",$time,y,q,r);
    #3 $strobe("%0d %b%b%b",$time,y,q,r);
    #6 a=1;
    #6 $strobe("%0d %b%b%b",$time,y,q,r);
  end
endmodule

//--- limits.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE
      (IOPATH a y (6))
      (IOPATH a q (6))
      (PATHPULSE a q (2) (4))
      (IOPATH a q ((6) () ()))
      (IOPATH a r (6))
      (PATHPULSEPERCENT a r (33) (67))))))
