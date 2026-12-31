// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o sim && ./sim 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 -DSTART design.sv -o start 2>&1 | FileCheck %s --check-prefix=WARN
// RUN: cd %t && ./start | FileCheck %s --check-prefix=TIME

// A record that matches nothing gives a warning. The later records of the file
// still apply (32.3, 32.5), at the start and later.
// CHECK-NOT: warning:
// CHECK: delays.sdf:{{[0-9:]+}}: warning: SDF IOPATH matches no module path
// CHECK-NEXT: 13 1
// CHECK-NOT: warning:
// WARN: delays.sdf:4:7: warning: SDF IOPATH matches no module path
// TIME: 13 1

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, output wire y);
  assign y=a;
  specify (a=>y)=6; endspecify
endmodule
module top;
  bit a;
  wire y;
  dut u(a,y);
  initial begin
`ifndef START
    #2;
`endif
    $sdf_annotate("delays.sdf",u);
  end
  initial #10 a=1;
  always @(posedge y) $display("%0d %b",$time,y);
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE
      (IOPATH a z (1))
      (IOPATH a y (3))))))
