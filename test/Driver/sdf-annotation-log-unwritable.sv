// RUN: %split-file %s %t
// RUN: cd %t && talos --execution-tier=native design.sv -o %t.exe
// RUN: mkdir -p %t/run/blocked.log
// RUN: cd %t/run && not %t.exe 2>&1 | FileCheck %s

// The log path is relative to simulation, where blocked.log is a directory.
// CHECK: could not open SDF annotation log 'blocked.log'

//--- design.sv
module top;
  initial begin
    $sdf_annotate("empty.sdf", top, , "blocked.log");
    $finish;
  end
endmodule

//--- empty.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)))
