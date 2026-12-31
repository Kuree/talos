// RUN: %talos -O2 --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s --check-prefix=LOOP

// A process that waits with an `iff` stays with the runtime and the rest of
// the design keeps the generated clock loop. The condition counts when the
// event happens (IEEE 1800-2023 9.4.2.3), and a change of it alone wakes
// nobody, whether a nonblocking assignment, a continuous assignment or a
// force writes it. A released net has the value of its driver again (10.6.2). The
// run enters the loop, also after the force, and never leaves the plan.
// The continuous assignment to `level` (watched by `iff`) stays with the
// runtime while the clock loop runs the flip-flops.
// PLAN: iff-wait-keeps-clock-loop.sv:[[#@LINE+13]]:{{[0-9]+}}: remark: the fast clock loop leaves this block to the runtime: continuous assignment in iff_wait_keeps_clock_loop: generated code cannot access this variable or net here
// PLAN-NOT: remark:
// CHECK: forced at 205
// CHECK-NEXT: forced at 315
// CHECK-NEXT: forced at 325
// CHECK-NEXT: enabled=24 levels=12 bus=7
// LOOP-DAG: aot_fallbacks=0
// LOOP-DAG: periodic_preparations={{([2-9]|[1-9][0-9]+)}}
module iff_wait_keeps_clock_loop;
  bit clk;
  int cycle;
  logic enable = 0;
  logic [3:0] lanes = 0;
  wire level = cycle[2] & cycle[3];
  int enabled, levels, bus;

  always #5 clk = ~clk;
  always_ff @(negedge clk) begin
    cycle <= cycle + 1;
    enable <= cycle[1];
    lanes <= cycle[4] ? 4'b0100 : 4'b000x;
  end

  initial forever begin @(posedge clk iff enable); enabled++; end
  initial forever begin @(posedge clk iff level); levels++; #1; end
  initial forever begin @(posedge clk iff lanes); bus++; #25; end
  wire off = 0;
  initial forever @(posedge clk iff off) $display("forced at %0t", $time);
  initial begin
    #202 force off = 1;
    #7 release off;
    #100 force off = 1;
    #20 release off;
  end
  initial begin
    #502 $display("enabled=%0d levels=%0d bus=%0d", enabled, levels, bus);
    $finish;
  end
endmodule
