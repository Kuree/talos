// RUN: cd %S && talos --std=1800-2023 -emit-talos %s -o - | FileCheck %s

// Match each SDF CELL to its own instance (32.4, lrm-2023.txt:60968–60975).
`timescale 1ns/1ns
module sdf_escape_leaf(input logic a, output wire z);
  assign z = a;
  specify
    (a => z) = (1, 1);
  endspecify
endmodule

module top;
  bit a;
  wire escaped_out, plain_out;
  sdf_escape_leaf \u.with.dot (a, escaped_out);
  sdf_escape_leaf plain(a, plain_out);
  initial $sdf_annotate("Inputs/sdf-escaped-instance.sdf");
endmodule

// CHECK-LABEL: talos.sv.symbol.instance {{.*}}name = "u.with.dot"
// CHECK: talos.sv.symbol.timing_path
// CHECK-SAME: timing_delay_fs = array<i64: 3000000, 3000000>
// CHECK-LABEL: talos.sv.symbol.instance {{.*}}name = "plain"
// CHECK: talos.sv.symbol.timing_path
// CHECK-SAME: timing_delay_fs = array<i64: 2000000, 2000000>
