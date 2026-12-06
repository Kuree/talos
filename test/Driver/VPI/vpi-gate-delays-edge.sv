// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 --native-scheduler=eval %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): at the clock edge at 25 a
// context import (35.5.3, lrm-2023.txt:64213) gives not g, a gate without a
// delay specification, rise 2 and fall 7 inside the eval plan's step. The
// counter update of that edge (NBA, 4.4.2.4, lrm-2023.txt:3532) reaches g
// in the same step, so the fall it causes takes g's fall delay, 7 (28.16,
// lrm-2023.txt:56470): 32, not 25. The put hands the owners that run g's
// code to their source processes at once, before the step goes on, and the
// plan, which does not take runtime deadlines as checkpoints, leaves for the
// runtime scheduler (DIAG). The bytecode twin is
// vpi-gate-delays-edge-bytecode.test.
// CHECK: 0 y=1
// CHECK-NEXT: 5 y=0
// CHECK-NEXT: 15 y=1
// CHECK-NEXT: 32 y=0
// CHECK-NEXT: 37 y=1
// CHECK-NEXT: 52 y=0
// CHECK-NEXT: 57 y=1
// CHECK-NEXT: 72 y=0
// CHECK-NEXT: 77 y=1
// CHECK-NEXT: seen=00111111
// CHECK-NOT: {{.}}

// DIAG-COUNT-3: talos-owner-transfer owner={{[0-9]+}} reason=vpi-delay time=25
// DIAG-NEXT: talos-owner-transfer owner={{[0-9]+}} reason=deoptimize time=25
// DIAG: talos-vpi-gate-delays sites=1 written=1 route=deopt moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=1

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [3:0] count = 0;
  logic [7:0] seen = 0;
  wire y;
  not g(y, count[0]);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  always #5 clk = !clk;
  always_ff @(posedge clk) begin
    if (count == 2 && put_gate_delays("top.g", 2, 7, 2) != 0)
      $fatal(1, "put");
    count <= count + 1;
  end
  always_ff @(negedge clk) seen <= {seen[6:0], y};
  always @(y) $display("%0t y=%b", $time, y);
  initial #80 $finish;
  final $display("seen=%b", seen);
endmodule
