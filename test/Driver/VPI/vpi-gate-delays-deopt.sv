// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-gate-delays-plugin.c -I%resource_dir/include -o %t.plugin.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %s %t.plugin.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): at 12 the plugin gives not g, a
// gate without a delay specification (zero delays, 28.16, lrm-2023.txt:56479),
// rise 2 and fall 7, and at 56 zero delays again. The eval plan runs g's code
// in its own body and does not take runtime deadlines as checkpoints, so it
// leaves for the runtime scheduler (DIAG), which runs g on bytecode. The AOT
// twin (vpi-gate-delays-deopt-aot.test) keeps its plan, and the bytecode twin
// (vpi-gate-delays-deopt-bytecode.test) has none; both expect the same
// transitions. The change pending at 56 keeps its time (an implementation
// choice in vpi_put_delays).
// CHECK: 0 y=1
// CHECK-NEXT: 5 y=0
// CHECK-NEXT: 17 y=1
// CHECK-NEXT: 32 y=0
// CHECK-NEXT: 37 y=1
// CHECK-NEXT: 52 y=0
// CHECK-NEXT: 57 y=1
// CHECK-NEXT: 65 y=0
// CHECK-NEXT: 75 y=1
// The fall at 32 comes after the sample at 30.
// CHECK-NEXT: seen=00111110
// CHECK-NOT: {{.}}

// The write at 12 takes the plan to the runtime scheduler, and the write at
// 56, after the plan has left, takes the runtime route.
// DIAG: talos-vpi-gate-delays sites=1 written=1 route=runtime+deopt moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=1

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [3:0] count = 0;
  logic [7:0] seen = 0;
  wire y;
  not g(y, count[0]);
  always #5 clk = !clk;
  always_ff @(posedge clk) count <= count + 1;
  always_ff @(negedge clk) seen <= {seen[6:0], y};
  always @(y) $display("%0t y=%b", $time, y);
  initial #80 $finish;
  final $display("seen=%b", seen);
endmodule
