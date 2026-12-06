// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 --native-scheduler=eval %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): at the clock edge at 15 the
// process counting edges, which stays with the runtime, stages an NBA to q,
// changes a, which readies the owners of not g and of the always block
// copying a, and then gives g, a gate without a delay specification (zero
// delays, 28.16, lrm-2023.txt:56479), rise 2 and fall 3. g has not run yet,
// so its change at 15 takes the rise delay (Table 28-9, lrm-2023.txt:56495).
// The eval plan takes runtime deadlines as checkpoints, so it moves only g's
// owner to its source process, on bytecode, and keeps the copy and the NBA
// (DIAG). The bytecode twin is vpi-gate-delays-ready-owner-bytecode.test.
// CHECK: 0 y=1
// CHECK-NEXT: 5 y=0
// CHECK-NEXT: 5 c=1 q=1
// CHECK-NEXT: 15 c=0 q=2
// CHECK-NEXT: 17 y=1
// CHECK-NEXT: 25 c=1 q=3
// CHECK-NEXT: 28 y=0
// CHECK-NEXT: 35 c=0 q=4
// CHECK-NEXT: 37 y=1
// CHECK-NEXT: edges=4.0
// CHECK-NOT: {{.}}

// DIAG: talos-owner-transfer owner={{[0-9]+}} reason=vpi-delay time=15
// DIAG: talos-vpi-gate-delays sites=1 written=1 route=per-owner moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=0

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic a = 0, c;
  logic [3:0] q = 0;
  real edges = 0.0;
  wire y;
  not g(y, a);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  always #5 clk = !clk;
  initial forever begin
    @(posedge clk);
    edges += 1.0;
    q <= q + 1;
    a = !a;
    if (edges == 2.0 && put_gate_delays("top.g", 2, 3, 4) != 0)
      $fatal(1, "put");
  end
  always @(a) c = a;
  always @(y) $display("%0t y=%b", $time, y);
  always @(q) $display("%0t c=%b q=%0d", $time, c, q);
  initial #40 $finish;
  final $display("edges=%0.1f", edges);
endmodule
