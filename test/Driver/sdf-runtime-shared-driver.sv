// RUN: %split-file %s %t
// RUN: talos -O0 --vpi=off %t/design.sv -o %t.exe
// RUN: %t.exe +sdf=%t/joint.sdf > %t.stdout 2> %t.stderr
// RUN: FileCheck %s --check-prefix=OUT --match-full-lines < %t.stdout
// RUN: FileCheck %s --check-prefix=WARN --match-full-lines < %t.stderr

// IEEE 1800-2023 32.3 (lrm-2023.txt:60954–60965) requires a warning for
// timing data the annotator cannot apply. The two outputs of one driver
// retain their delays, and the independent driver uses the valid record.
// OUT: shared=11,11 independent=14
// WARN-NOT: warning:
// WARN: {{.*}}joint.sdf:4:7: warning: IOPATH has no writable{{.*}}
// WARN-NEXT: {{.*}}joint.sdf:5:7: warning: IOPATH has no writable{{.*}}
// WARN-NOT: warning:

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
    string path;
    if (!$value$plusargs("sdf=%s", path))
      $fatal(1, "SDF path is required");
    #2 $sdf_annotate(path, u);
    #8 a = 1;
    #5 $display("shared=%0d,%0d independent=%0d", at_y, at_z, at_w);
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
