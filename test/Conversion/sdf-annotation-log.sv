// RUN: %split-file %s %t
// RUN: cd %t && talos --std=1800-2023 -emit-talos design.sv -o - | FileCheck %s --check-prefix=IR
// RUN: test ! -e %t/annotations.log

// Clause 32.9 (lrm-2023.txt:61511–61512) logs each annotation in the named file.
// IR-LABEL: talos.sv.symbol.instance {{.*}}name = "logged"
// IR: talos.sv.symbol.timing_path
// IR-SAME: timing_delay_fs = array<i64: 3000000, 3000000>
// IR-LABEL: talos.sv.symbol.instance {{.*}}name = "plain"
// IR: talos.sv.symbol.timing_path
// IR-SAME: timing_delay_fs = array<i64: 3000000, 3000000>

//--- design.sv
`timescale 1ns/1ns
module leaf(input logic a, output wire z);
  assign z = a;
  specify
    (a => z) = (1, 1);
  endspecify
endmodule

module top;
  bit a;
  wire logged_out, plain_out;
  leaf logged(a, logged_out);
  leaf plain(a, plain_out);
  initial begin
    $sdf_annotate("timing.sdf", logged, , "annotations.log");
    $sdf_annotate("timing.sdf", plain);
  end
endmodule

//--- timing.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a z (3) (3))))))
