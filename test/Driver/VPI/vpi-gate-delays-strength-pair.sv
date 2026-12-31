// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --native-scheduler=generic --std=1800-2023 --top=top --vpi=full -O1 %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): vpi_put_delays gives bufif1 t,
// which has no delay specification (zero delays, 28.16, lrm-2023.txt:56479),
// rise 2, fall 3 and turn-off 4 at 1, rise 6, fall 7 and turn-off 8 at 11,
// and rise 9, fall 10 and turn-off 11 at 22. Its output is a pair of polarity
// banks. Each transition takes the delay Table 28-9 (lrm-2023.txt:56495)
// selects; one to H, which a control of x or z with data 1 drives (Table
// 28-5, lrm-2023.txt:55294), takes the delay of one to x (28.6,
// lrm-2023.txt:55272). As in vpi-gate-delays-pending.sv, a new output equal
// to the scheduled one keeps its time (10.3.3, lrm-2023.txt:15960), and a
// delay write leaves a scheduled transition alone (an implementation choice
// in vpi_put_delays).
// CHECK: 0 z
// At 5 the control rises: a fall after 3.
// CHECK-NEXT: 8 0
// At 10 the control falls: a turn-off for 14, which the write at 11 and the
// same output at 12 leave at 14.
// CHECK-NEXT: 14 z
// At 20 the control becomes x: H for 26, which the write at 22 and H again,
// with a z control, at 23 leave at 26.
// CHECK-NEXT: 26 x
// At 30 the control rises: from x to 1 after 9.
// CHECK-NEXT: 39 1
// At 40 the enabled data becomes z: x after 9, the least.
// CHECK-NEXT: 49 x
// CHECK-NOT: {{.}}

// The output's two polarity banks are two sites of the process that moves
// to bytecode (DIAG).
// DIAG: talos-vpi-gate-delays sites=2 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=0

`timescale 1ns / 1ns
module top;
  reg a = 0, en = 0;
  wire w;
  bufif1 t(w, a, en);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  initial $monitor("%0t %b", $time, w);
  initial begin
    #1 if (put_gate_delays("top.t", 2, 3, 4) != 0) $fatal(1, "put");
    #4 en = 1;
    #5 en = 0;
    #1 if (put_gate_delays("top.t", 6, 7, 8) != 0) $fatal(1, "put");
    #1 a = 1;
    #8 en = 1'bx;
    #2 if (put_gate_delays("top.t", 9, 10, 11) != 0) $fatal(1, "put");
    #1 en = 1'bz;
    #7 en = 1;
    #10 a = 1'bz;
    #20 $finish;
  end
endmodule
