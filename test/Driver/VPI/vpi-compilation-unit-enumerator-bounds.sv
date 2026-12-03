// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %S/Inputs/vpi-unit-enumerator-other.sv %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitEnumeratorBounds
// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-slang %S/Inputs/vpi-unit-enumerator-other.sv %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' -o %t.imported.mlir
// RUN: env TALOS_TEST_INPUT=%t.imported.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitEnumeratorBounds
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode -DEXECUTE %S/Inputs/vpi-unit-enumerator-other.sv %s -o %t.bytecode && %t.bytecode
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=native -DEXECUTE %S/Inputs/vpi-unit-enumerator-other.sv %s -o %t.native && %t.native

typedef enum logic signed [7:0] { COUNT = 2 } delay_kind;
typedef delay_kind delay_alias;
delay_alias aliased_delay;

enum bit [3:0] { ANON_COUNT = 3 } anonymous_delay;

sequence named_bound(int n, bit a, bit b);
  a ##(n + COUNT) b;
endsequence

sequence anonymous_bound(int n, bit a, bit b);
  a ##(n + ANON_COUNT) b;
endsequence

module top;
`ifdef EXECUTE
  bit clk, a = 1, b;
  int hits;
  always #1 clk = !clk;
  cover sequence (@(posedge clk) named_bound(0, a, b)) hits++;
  initial begin
    #2 a = 0;
    #2 b = 1;
    #2 b = 0;
    #4;
    if (hits != 1)
      $fatal(1, "incorrect enumerator delay");
    $finish;
  end
`endif
endmodule
