// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.PrimitiveAuthoredDelays
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=max -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.PrimitiveAuthoredDelays

`timescale 1ns/1ps
primitive udp_buffer(y, i);
  output y;
  input i;
  table
    0 : 0;
    1 : 1;
  endtable
endprimitive

`delay_mode_zero
module zero_mode(input a, output b);
  buf #(2, 3) g(b, a);
endmodule
`delay_mode_distributed

module top;
  specparam D = 2;
  let delay_let = 10;
  logic [1:0] a = 0;
  logic enable = 1;
  wire by_label, explicit_zero, omitted, suppressed_out, by_let, spare_out;
  wire [1:0] gate_outputs, switch_a, switch_b, udp_outputs;
  buf #(D) single(by_label, a[0]);
  buf #0 zero(explicit_zero, a[0]);
  buf absent(omitted, a[0]);
  buf #(delay_let) let_gate(by_let, a[0]);
  bufif1 #(D + 1, (4:5:6), 7ns) gates[1:0](gate_outputs, a, enable);
  buf gates_spare(spare_out, a[0]);
  assign switch_a = a;
  tranif1 #(2, 3) switches[1:0](switch_a, switch_b, enable);
  udp_buffer #(8, 9) udps[1:0](udp_outputs, a);
  zero_mode suppressed(a[0], suppressed_out);
endmodule
