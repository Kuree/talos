// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o /dev/null 2>&1 | FileCheck %s

// Triggering a named event unblocks the processes waiting for it (IEEE
// 1800-2023 15.5.1, 15.5.2), a runtime service. An eval body that triggers
// one runs at a runtime checkpoint, outside the generated hot closure, which
// cannot call the runtime.
// CHECK: talos eval checkpoint admission: actor={{[0-9]+}} function={{.+}} reason=runtime-state-access operation=simulation.event.trigger
// CHECK-NOT: hot closure calls runtime

module top;
  bit clk = 0;
  int q, n;
  event e;
  always #5 clk = ~clk;
  always @(posedge clk) begin q = q + 1; if (q == 3) -> e; end
  always @(e) n++;
  initial #60 $finish;
endmodule
