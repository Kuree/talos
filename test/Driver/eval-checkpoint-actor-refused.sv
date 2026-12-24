// RUN: not talos -O3 --native-scheduler=eval %s -o %t 2>&1 | FileCheck %s --check-prefix=FORCED
// RUN: talos -O3 --fallback-report=%t.json %s -o %t && %t | FileCheck %s
// RUN: FileCheck %s --check-prefix=FALLBACK < %t.json

// The always spawns a process of dynamic multiplicity, so the runtime has to
// run it, and no eval body is left. An eval scheduler that was asked for by
// name is refused with the process and the reason.
// FORCED: eval-checkpoint-actor-refused.sv":[[#@LINE+11]]:{{.*}}error: the design cannot run on the eval scheduler: this process needs the runtime, and the design keeps no generated eval body; use --native-scheduler=auto or generic
// FORCED: note: needs the runtime here: dynamic spawn multiplicity

// By default the design runs on the generic scheduler.
// FALLBACK: "detail":"dynamic spawn multiplicity","kind":"checkpoint"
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
