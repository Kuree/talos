// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %S/Inputs/vpi-unit-assertion-other.sv %s -o %t.read.mlir
// RUN: FileCheck %s --check-prefix=DECLARATION < %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitAssertionBodies
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %S/Inputs/vpi-unit-assertion-other.sv %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitAssertionBodies
// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-slang %S/Inputs/vpi-unit-assertion-other.sv %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' -o %t.imported.mlir
// RUN: env TALOS_TEST_INPUT=%t.imported.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitAssertionBodies
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -DACTUAL_CALLS %S/Inputs/vpi-unit-assertion-other.sv %s -o %t.exe && %t.exe
// DECLARATION-NOT: $sequence_endpoint

bit clk, reset, hold_value;

sequence direct(bit x = 1);
  x;
endsequence

sequence delayed(bit first, bit second);
  first ##1 second;
endsequence

sequence symbolic(int wait_count, bit x);
  x ##wait_count x;
endsequence

sequence untyped_body(x);
  ((x));
endsequence

sequence sequence_body(sequence s);
  s;
endsequence

sequence sequence_repeat(sequence s);
  s[*2];
endsequence

sequence untyped_match(x, int y = 2, local input int z = 5);
  int saved;
  (x, saved = y + z) ##1 (saved > 0);
endsequence

sequence root_match(x, int y);
  int saved;
  (x, saved = y);
endsequence

sequence untyped_computation(x);
  !x;
endsequence

property property_body(property p);
  p;
endproperty

property implication_body(property p);
  1 |-> p;
endproperty

property property_match(bit x);
  int saved;
  (x, saved = 1);
endproperty

property checked(bit x, bit y = 1);
  @(posedge clk) disable iff (reset) x |=> y;
endproperty

property fixed_value(bit unused);
  @(posedge clk) disable iff (reset) hold_value;
endproperty

property formal_guard(bit stop, bit expected);
  @(posedge clk) disable iff (stop) expected;
endproperty

sequence endpoint(bit x);
  @(posedge clk) x;
endsequence

property unused_endpoint(bit x);
  @(posedge clk) endpoint(x).triggered;
endproperty

module top;
`ifdef ACTUAL_CALLS
  bit a, b;
  first_call: assert property (checked(a, b));
  second_call: assert property (checked(b));
`endif
endmodule
