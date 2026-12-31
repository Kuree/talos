// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --native-scheduler=generic --std=1800-2023 --top=top --vpi=full -O1 %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): vpi_put_delays gives delays to
// b[1] and b[2] of the gate array b, which has no delay specification (zero
// delays, 28.16, lrm-2023.txt:56479). The array's elements share their code,
// which moves to bytecode, but b[0] and b[3] keep zero delays. The bytecode
// twin (vpi-gate-delays-array-bytecode.test) expects the same transitions.
// CHECK: 0 0000
// b[2] rises after 2 and b[1] after 3 (Table 28-9, lrm-2023.txt:56495);
// b[0] and b[3] at once.
// CHECK-NEXT: 10 1001
// CHECK-NEXT: 12 1101
// CHECK-NEXT: 13 1111
// CHECK-NEXT: 20 0111
// CHECK-NEXT: 24 0101
// CHECK-NEXT: 30 1100
// CHECK-NEXT: 33 1110
// CHECK-NEXT: 36 1010
// CHECK-NOT: {{.}}

// The array's four outputs are four sites of one process, which moves to
// bytecode (DIAG).
// DIAG: talos-vpi-gate-delays sites=4 written=2 route=runtime moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=0

`timescale 1ns / 1ns
module top;
  reg [3:0] a = 0;
  wire [3:0] y;
  buf b[3:0] (y, a);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  initial $monitor("%0t %b", $time, y);
  initial begin
    #1 if (put_gate_delays("top.b[1]", 3, 4, 5) != 0) $fatal(1, "put");
    if (put_gate_delays("top.b[2]", 2, 6, 5) != 0) $fatal(1, "put");
    #9 a = 4'b1111;
    #10 a = 4'b0101;
    #10 a = 4'b1010;
    #10 $finish;
  end
endmodule
