// RUN: talos -O3 --vpi=full --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 6.16, 38.15: with full VPI access a client may read or put a
// string variable at any time, so generated code does not address its word in
// place: a clocked process that appends to a string keeps its runtime
// checkpoint and the design still compiles to generated code.
module native_eval_string_vpi;
  logic clk = 0;
  string s = "";
  always #5 clk = ~clk;
  always @(posedge clk) s = {s, "ab"};
  initial #105 begin
    $display("len=%0d", s.len());
    $finish;
  end
endmodule

// PLAN-NOT: compiling again with the generic scheduler
// PLAN: eval executor inventory:
// CHECK: len=22
