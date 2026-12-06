// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-gate-delays-watch.c -I%resource_dir/include -o %t.plugin.so
// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 --native-scheduler=generic %s %t.plugin.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.36.1 (lrm-2023.txt:74040): a value change callback on mid
// runs when first's drive changes it, and gives second, a gate without a delay
// specification (zero delays, 28.16, lrm-2023.txt:56479), rise and fall delays
// 5 (38.32, lrm-2023.txt:73304). second's drive of y, which follows in the
// same activation when one region kernel runs both gates, schedules with
// them: y rises at 15, not 10, and falls at 35. The AOT twin
// (vpi-gate-delays-watch-aot.test) and the bytecode twin
// (vpi-gate-delays-watch-bytecode.test) expect the same.
// CHECK: 0 y=0
// CHECK-NEXT: 15 y=1
// CHECK-NEXT: 35 y=0
// CHECK-NOT: {{.}}

// The watch moves the kernel, which publishes mid before second's site drive,
// to bytecode before the put: no deoptimization. Every wake of the kernel runs
// second's site drive, and site_stores counts those visits.
// DIAG: talos-vpi-gate-delays sites=2 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores=4 deoptimized=0

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire mid, y;
  buf first(mid, a);
  buf second(y, mid);
  always @(y) $display("%0t y=%b", $time, y);
  initial begin
    #10 a = 1;
    #20 a = 0;
    #20 $finish(0);
  end
endmodule
