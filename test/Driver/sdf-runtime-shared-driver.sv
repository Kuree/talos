// RUN: %split-file %s %t
// RUN: cd %t && talos -O0 design.sv -o native && ./native 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o bc && ./bc 2>&1 | FileCheck %s

// IOPATH annotates each port pair, even for the outputs of a single
// continuous assignment (32.4.1).
// CHECK-NOT: warning:
// CHECK: shared=18,19 independent=14
// CHECK-NOT: warning:

//--- design.sv
module sdf_joint_cell(input wire a, output wire y, z, w);
  timeunit 1ns; timeprecision 1ns;
  assign {y, z} = {a, a};
  assign w = a;
  specify
    (a => y) = 1;
    (a => z) = 1;
    (a => w) = 1;
  endspecify
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit a;
  wire y, z, w;
  sdf_joint_cell u(a, y, z, w);
  int at_y, at_z, at_w;
  always @(posedge y) at_y = int'($time);
  always @(posedge z) at_z = int'($time);
  always @(posedge w) at_w = int'($time);
  initial begin
    #2 $sdf_annotate("joint.sdf", u);
    #8 a = 1;
    #10 $display("shared=%0d,%0d independent=%0d", at_y, at_z, at_w);
    $finish;
  end
endmodule

//--- joint.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_joint_cell") (INSTANCE)
    (DELAY (ABSOLUTE
      (IOPATH a y (8))
      (IOPATH a z (9))
      (IOPATH a w (4))))))
