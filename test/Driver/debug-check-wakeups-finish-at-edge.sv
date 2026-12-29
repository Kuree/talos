// RUN: talos -O3 --debug-check-wakeups %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --native-scheduler=eval --debug-check-wakeups %s -o %t.eval && %t.eval | FileCheck %s
// RUN: talos -O0 --debug-check-wakeups %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic --debug-check-wakeups %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos --execution-tier=bytecode --debug-check-wakeups %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.3, 20.2: $finish meeting a clock edge ends normal
// scheduling immediately; deferred generated ready bits left in the
// interrupted time slot are not missed wake-ups under --debug-check-wakeups.

module observer(input wire clk, input wire reset, output int f);
  assert property(@(posedge clk) disable iff(reset) 1 |=> 0) else f++;
endmodule

module top;
  bit clk, reset_l, x;
  int n, f;
  always @(negedge clk)
    if (reset_l) n <= n + 1;
  observer o(clk, x & reset_l, f);
  always @(posedge clk) x <= n[0];
  bit [15:0] q[64];
  for (genvar i = 0; i < 64; ++i)
    always_ff @(posedge clk) q[i] <= q[i] + i;
  initial begin
    reset_l = 1;
    #55 $display("done q=%0d", q[4]);
    $finish(0);
  end
  final $display("final q=%0d", q[4]);
  initial forever clk = #5 !clk;
endmodule

// CHECK: done q=20
// CHECK-NEXT: final q=20
