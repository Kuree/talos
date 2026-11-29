// RUN: talos -O3 --two-state --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 not --status=19 %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 13.3, 13.5, 20.10, 9.2.3: a clocked process calls a task that
// may $fatal. The task becomes a function copy and the process stays in
// generated eval code. When the task requests the end of the simulation, its
// caller skips the rest, the copy of the output argument to its actual among
// it (a task that never returns copies nothing out), and the slot's NBAs stay
// uncommitted before the final procedure.
module native_eval_task_fatal;
  logic clk = 0;
  logic [7:0] a = 0, b = 0, got = 0;
  always #5 clk = ~clk;
  task automatic check(input logic [7:0] v, output logic [7:0] o);
    o = v + 8'd100;
    if (v == 8'd4) $fatal(1, "bad v=%0d", v);
    o = v;
  endtask
  always_ff @(posedge clk) a <= a + 8'd1;
  always @(posedge clk) begin
    b <= b + 8'd2;
    check(a, got);
  end
  final $display("final a=%0d b=%0d got=%0d t=%0t", a, b, got, $time);
endmodule

// PLAN-NOT: withheld actor
// PLAN-NOT: compiling again with the generic scheduler
// PLAN: eval executor inventory: {{.*}}runtime_checkpoints=0
// CHECK: FATAL: {{.*}}native-eval-task-fatal.sv:[[# @LINE - 14]]: native_eval_task_fatal.check: simulation time 45: bad v=4
// CHECK-NEXT: final a=4 b=8 got=3 t=45
// CHECK: talos-signal-diagnostics
// CHECK-SAME: aot_fallbacks=0 aot_checkpoints=0
