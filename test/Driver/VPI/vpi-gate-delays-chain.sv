// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --native-scheduler=generic --std=1800-2023 --top=top --vpi=full -O1 %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): vpi_put_delays gives delays to xor
// gs[2].x, a gate without a delay specification (zero delays, 28.16,
// lrm-2023.txt:56479) inside a chain of gates; the other gates keep driving
// plainly. The bytecode twin (vpi-gate-delays-chain-bytecode.test) expects the
// same transitions.
// CHECK: 0 1111
// CHECK-NEXT: 10 0101
// A rise of y[1] makes y[2] fall after its fall delay, 4 (Table 28-9,
// lrm-2023.txt:56495).
// CHECK-NEXT: 20 0110
// CHECK-NEXT: 24 1010
// CHECK-NEXT: 30 1001
// CHECK-NEXT: 33 0101
// CHECK-NEXT: 40 0110
// An input change that restores the output deschedules the pending fall and
// schedules nothing, the rule of a continuous assignment's delay (10.3.3,
// lrm-2023.txt:15960), which Talos applies to gate delays.
// CHECK-NEXT: 42 0101
// CHECK-NEXT: 50 0110
// Zero delays again: the next change still cancels the pending fall, then a
// later one drives at once.
// CHECK-NEXT: 52 0101
// CHECK-NEXT: 60 1010
// CHECK-NOT: {{.}}

// The runtime scheduler moves the one process that drives gs[2].x to
// bytecode; the other three gates keep driving natively (DIAG).
// DIAG: talos-vpi-gate-delays sites=4 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=0

`timescale 1ns / 1ns
module top;
  reg a = 0, b = 0;
  wire [3:0] y;
  nand n0(y[0], a, b);
  for (genvar g = 1; g < 4; g++) begin : gs
    xor x(y[g], y[g-1], a);
  end
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  initial $monitor("%0t %b", $time, y);
  initial begin
    #1 if (put_gate_delays("top.gs[2].x", 3, 4, 3) != 0) $fatal(1, "put");
    #9 a = 1;
    #10 b = 1;
    #10 b = 0;
    #10 b = 1;
    #2 b = 0;
    #8 b = 1;
    #1 if (put_gate_delays("top.gs[2].x", 0, 0, 0) != 0) $fatal(1, "put");
    #1 b = 0;
    #8 b = 1;
    #1 $finish;
  end
endmodule
