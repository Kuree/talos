// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 20.2, 9.2.3, 4.5: without a periodic clock the runtime
// calls the generated eval coordinator, and no periodic loop publishes the
// termination word. An owner's inline $finish still ends the time slot: the
// coordinator publishes the word itself on entry and polls it after the
// owner, so the process its blocking write would wake never runs and its NBA
// is never committed before the final procedure.
module native_eval_inline_finish_runtime_coordinator;
  logic [7:0] a = 0, d = 0;
  logic go = 0;
  initial #3 go = 1;
  always @(posedge go) begin
    a <= 8'd1;
    d = 8'd5;
    $finish;
  end
  always @(d) $display("woken d=%0d t=%0t", d, $time);
  final $display("final a=%0d d=%0d t=%0t", a, d, $time);
endmodule

// PLAN-NOT: compiling again with the generic scheduler
// PLAN: eval executor inventory: {{.*}}runtime_checkpoints=0
// CHECK: $finish: {{.*}}native-eval-inline-finish-runtime-coordinator.sv:[[# @LINE - 8]]: simulation time 3
// CHECK-NOT: woken
// CHECK: final a=0 d=5 t=3
// CHECK: talos-signal-diagnostics
// CHECK-SAME: aot_fallbacks=0 aot_checkpoints=0 aot_terminal_checkpoints=0
