// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval fallback-report=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=FALLBACK < %t.trace
// RUN: FileCheck %s < %t.mlir

// The always spawns a process of dynamic multiplicity, so it is a runtime
// checkpoint actor, and forced eval admits no executor and turns itself off.
// Only the eval coordinator gives a checkpoint actor's bytecode the generated
// stores, so the design falls back to the generic scheduler as Auto does. The
// legacy AOT executor would run that bytecode on the runtime's own state copy,
// which never sees the initial's store to en.
// FALLBACK: talos fallback: {"blocker":"{{.*}}","detail":"dynamic spawn multiplicity","kind":"checkpoint","loc":"{{.*}}","owner":"{{unit_[0-9]+}}","reason":"runtime-checkpoint-actor"}
// FALLBACK: talos fallback: {"kind":"eval-disabled","loc":"{{.*}}","reason":"no-executors"}
// FALLBACK: talos fallback: {"kind":"aot-disabled","loc":"{{.*}}","reason":"partial-eval-disabled"}
// FALLBACK-NOT: talos fallback:
// CHECK-NOT: __talos_aot_schedule_plan_v1

module eval_no_executor;
  bit clk, en;
  int n, m;
  always @(posedge clk) if (en) fork n++; join_none else m++;
  initial begin
    #1 en = 1;
    #1 clk = 1;
  end
endmodule
