// RUN: %split-file %s %t
// RUN: cd %t && not talos --std=1800-2023 -emit-talos input.sv -o /dev/null 2>&1 | FileCheck %s
// CHECK: label.sdf:3:22: error: specparam 'B' has no known value after this SDF LABEL

//--- input.sv
`timescale 1ns / 1ps
module top;
  function automatic int next_value(int input_value);
    return input_value + 1;
  endfunction
  specparam A = 3, B = next_value(A);
  initial $sdf_annotate("label.sdf");
endmodule

//--- label.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (LABEL (ABSOLUTE (A 9)))))
