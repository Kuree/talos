// RUN: talos -O3 --two-state --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 not --status=19 %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 20.10, 20.2, 9.2.3: a $fatal in a clocked owner of the
// periodic loop runs inline in generated code. It requests termination and
// the loop polls the termination word right after that owner, so no further
// owner runs and the slot's NBAs stay uncommitted, including those of the
// clk2 domain whose edge shares time 45; the runtime then runs the final
// procedure without abandoning the generated plan.
module native_eval_inline_fatal;
  logic clk = 0, clk2 = 0;
  logic [7:0] a = 0, b = 0, c = 0;
  always #5 clk = ~clk;
  always #9 clk2 = ~clk2;
  always_ff @(posedge clk) a <= a + 8'd1;
  always_ff @(posedge clk) begin
    b <= b + 8'd2;
    if (a == 8'd4) $fatal(1, "stop a=%0d", a);
  end
  always_ff @(posedge clk2) c <= c + 8'd1;
  final $display("final a=%0d b=%0d c=%0d t=%0t", a, b, c, $time);
endmodule

// PLAN-NOT: compiling again with the generic scheduler
// PLAN: eval executor inventory: {{.*}}runtime_checkpoints=0
// CHECK: FATAL: {{.*}}native-eval-inline-fatal.sv:[[# @LINE - 8]]: native_eval_inline_fatal: simulation time 45: stop a=4
// CHECK-NEXT: final a=4 b=8 c=2 t=45
// CHECK: talos-signal-diagnostics
// CHECK-SAME: aot_fallbacks=0 aot_checkpoints=0 aot_terminal_checkpoints=0
