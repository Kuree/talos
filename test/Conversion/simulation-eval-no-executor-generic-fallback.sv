// RUN: talos -emit-slang %s | not talos-opt --test-talos-native-backend='scheduler=eval' -o %t.eval 2>&1 | FileCheck %s --check-prefix=FORCED
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto fallback-report=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=FALLBACK < %t.trace
// RUN: FileCheck %s < %t.mlir

// The always spawns a process of dynamic multiplicity, so it is a runtime
// checkpoint actor, and no eval executor is left. Only the eval coordinator
// gives a checkpoint actor's bytecode the generated stores: the legacy AOT
// executor would run that bytecode on the runtime's own state copy, which never
// sees the initial's store to en. So the automatic choice falls back to the
// generic scheduler, and an eval scheduler that was asked for is refused.
// FORCED: error: the design cannot run on the eval scheduler: this process needs the runtime, and the design keeps no generated eval body; use --native-scheduler=auto or generic
// FORCED: note: needs the runtime here: dynamic spawn multiplicity
// FALLBACK: talos fallback: {"blocker":"{{.*}}","detail":"dynamic spawn multiplicity","kind":"checkpoint","loc":"{{.*}}","owner":"{{unit_[0-9]+}}","reason":"runtime-checkpoint-actor"}
// FALLBACK: talos fallback: {"detail":"inexact-static-fanout","kind":"aot-disabled","loc":"{{.*}}","reason":"partial-auto-fallback"}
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
