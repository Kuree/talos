// RUN: cd %S && not talos -emit-slang %s -o %t.mlir 2>&1 | FileCheck %s

module sdf_mtm_dummy;
endmodule

module sdf_mtm_invalid;
  sdf_mtm_dummy dut();
  initial begin
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut, "", "", "FASTEST");
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut, "config.sdfcfg");
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut,
                  "", "", "TOOL_CONTROL", "2:2");
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut,
                  "", "", "TOOL_CONTROL", "1::2");
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut,
                  "", "", "TOOL_CONTROL", "a:b:c");
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut,
                  "", "", "TOOL_CONTROL", "1:1:1:1");
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut,
                  "", "", "TOOL_CONTROL", "-1:1:1");
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut,
                  "", "", "TOOL_CONTROL", "1:1:1", "FROM_FASTEST");
    $sdf_annotate("Inputs/sdf-mtm-selection.sdf", dut, "", "", "");
  end
endmodule

// CHECK-DAG: error: invalid $sdf_annotate mtm_spec; expected MINIMUM, TYPICAL, MAXIMUM, or TOOL_CONTROL
// CHECK-DAG: error: invalid $sdf_annotate mtm_spec; expected MINIMUM, TYPICAL, MAXIMUM, or TOOL_CONTROL
// CHECK-DAG: error: static $sdf_annotate does not support a nonempty config_file argument
// CHECK-DAG: error: invalid $sdf_annotate scale_factors; expected three decimals separated by colons
// CHECK-DAG: error: invalid $sdf_annotate scale_factors; expected three decimals separated by colons
// CHECK-DAG: error: invalid $sdf_annotate scale_factors; expected three decimals separated by colons
// CHECK-DAG: error: invalid $sdf_annotate scale_factors; expected three decimals separated by colons
// CHECK-DAG: error: invalid $sdf_annotate scale_factors; factors must be nonnegative
// CHECK-DAG: error: invalid $sdf_annotate scale_type; expected FROM_MTM, FROM_MINIMUM, FROM_TYPICAL, or FROM_MAXIMUM
