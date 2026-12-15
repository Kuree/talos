// RUN: talos -O3 --native-scheduler=eval --fallback-report=%t.json %s -o %t && %t | FileCheck %s
// RUN: FileCheck %s --check-prefix=FALLBACK < %t.json

// The always spawns a process of dynamic multiplicity, so it is a runtime
// checkpoint actor, and forced eval admits no executor and turns itself off
// after static NBA lowering, which cannot be undone. The driver compiles the
// design again with the generic scheduler instead of refusing it.
// FALLBACK: {"blocker":"{{.*}}","detail":"dynamic spawn multiplicity","kind":"checkpoint","loc":"{{.*}}","owner":"{{unit_[0-9]+}}","reason":"runtime-checkpoint-actor"}
// FALLBACK: {"kind":"eval-disabled","reason":"no-executors"}
// FALLBACK: {"detail":"partial eval ownership failed after static NBA lowering","kind":"aot-disabled","reason":"generic-scheduler-retry"}
// CHECK: n=5 cnt=5

module top;
  bit clk = 0;
  int n, cnt;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    cnt <= cnt + 1;
    fork begin #2 n++; end join_none
  end
  initial begin
    #52 $display("n=%0d cnt=%0d", n, cnt);
    $finish;
  end
endmodule
