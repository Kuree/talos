// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 6.16, 10.6.2: a procedural force anywhere in the design keeps
// string variables off direct generated access (it guards a packed root only
// where it acts), so a clocked process that appends to a string keeps its
// runtime checkpoint and the design still compiles to generated code.
module native_eval_string_override;
  logic clk = 0;
  string s = "";
  logic [3:0] other = 0;
  always #5 clk = ~clk;
  initial begin
    #13 force other = 4'h5;
    #20 release other;
  end
  always @(posedge clk) s = {s, "ab"};
  initial #105 begin
    $display("len=%0d other=%0d", s.len(), other);
    $finish;
  end
endmodule

// PLAN-NOT: compiling again with the generic scheduler
// PLAN: eval executor inventory:
// CHECK: len=22 other=5
