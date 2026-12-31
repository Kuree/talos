// RUN: talos --std=1800-2023 --top=top --vpi=read --timing=max -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.PrimitiveDelayBanks
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=max -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.PrimitiveDelayBanks
// RUN: %target_clang %target_pic -c %S/Inputs/vpi-primitive-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -DRUN_ACTOR -O3 --execution-tier=native %s %t.probe.o -o %t.native && %t.native
// RUN: talos --std=1800-2023 --top=top --vpi=full -DRUN_ACTOR -O3 --execution-tier=bytecode %s %t.probe.o -o %t.bytecode && %t.bytecode

`timescale 1ns/1ns
module path_cell(input a, output y);
  buf #(2, 3) g(y, a);
  specify
    (a => y) = (5, 6);
  endspecify
endmodule

module top;
  logic a = 0, en = 1;
  wire #(20, 30, 40) n, sibling;
  bufif1 #((1:2:3), (4:5:6), (7:8:9)) g(n, a, en), other(sibling, a, en);
  wire path_out, immediate, tri_value;
  path_cell path_inst(a, path_out);
  buf plain(immediate, a);
  bufif1 #(1, 2, 3) live_gate(tri_value, a, en);
  logic variable_out;
  wire net_out;
  buf #(2, 3) mixed(variable_out, net_out, a);
  wire anonymous_out;
  buf (anonymous_out, a);
  logic [1:0] array_inputs = 0;
  wire [1:0] array_outputs;
  buf #(1, 2) gates[1:0](array_outputs, array_inputs);
`ifdef RUN_ACTOR
  import "DPI-C" context function int replace_gate_delays();
  // At 10 the new gate delay of 8 wins over 5. At 27 the path delay
  // of 6 wins over 4 (30.6). Each is measured from the input change.
  time path_change;
  always @(path_out) path_change = $time;
  initial begin
    #5;
    if (replace_gate_delays() != 0)
      $fatal(1, "could not write the primitive delays");
    #5 a = 1;
    #1;
    if (tri_value !== 0 || immediate !== 0) $fatal;
    #2;
    if (tri_value !== 1 || immediate !== 0) $fatal;
    #3;
    if (immediate !== 1 || path_out !== 0) $fatal;
    #4 en = 0;
    #5;
    if (tri_value !== 1 || path_out !== 1 || path_change != 18) $fatal;
    #2;
    if (tri_value !== 1'bz) $fatal;
    a = 0;
    #7;
    if (path_out !== 0 || path_change != 33) $fatal;
    $finish;
  end
`endif
endmodule
