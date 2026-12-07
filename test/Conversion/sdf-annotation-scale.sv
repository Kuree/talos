// RUN: %split-file %s %t
// RUN: cd %t && talos --std=1800-2023 -emit-talos design.sv -o - | FileCheck %s

// Clause 32.9 (lrm-2023.txt:61531–61538,61555–61565) applies a factor to
// the selected source corner before rounding to the target precision.
// CHECK-LABEL: talos.sv.symbol.instance {{.*}}name = "scaled_typical"
// CHECK: talos.sv.symbol.timing_path
// CHECK-SAME: timing_delay_fs = array<i64: 5000000, 5000000>
// CHECK-LABEL: talos.sv.symbol.instance {{.*}}name = "max_to_min"
// CHECK: talos.sv.symbol.timing_path
// CHECK-SAME: timing_delay_fs = array<i64: 6000000, 6000000>
// CHECK-LABEL: talos.sv.symbol.instance {{.*}}name = "plain"
// CHECK: talos.sv.symbol.timing_path
// CHECK-SAME: timing_delay_fs = array<i64: 2000000, 2000000>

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
  wire s, m, p;
  leaf scaled_typical(a, s);
  leaf max_to_min(a, m);
  leaf plain(a, p);
  initial begin
    $sdf_annotate("timing.sdf", scaled_typical, , , "TYPICAL", "2:3:4");
    $sdf_annotate("timing.sdf", max_to_min, , , "MINIMUM", "2:3:4",
                  "FROM_MAXIMUM");
    $sdf_annotate("timing.sdf", plain, , , "TYPICAL");
  end
endmodule

//--- timing.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a z (1:1.5:3) (1:1.5:3))))))
