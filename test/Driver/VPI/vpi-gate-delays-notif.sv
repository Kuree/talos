// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --native-scheduler=generic --std=1800-2023 --top=top --vpi=full -O1 %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): vpi_put_delays gives notif0 n,
// which has no delay specification (zero delays, 28.16, lrm-2023.txt:56479),
// rise 2, fall 3 and turn-off 4, and later only rise 5 and fall 6, which
// make its turn-off delay 5, the lesser (28.16). Each output transition takes
// the delay Table 28-9 (lrm-2023.txt:56495) selects. A pullup (28.10,
// lrm-2023.txt:55534) also drives w, so a turned-off n leaves w at 1. With an
// unknown enable n drives H or L (Table 28-5, lrm-2023.txt:55294), a
// transition to x that takes the least delay: H, strong 1 or high impedance,
// resolves with the pull 1 to 1, and L, strong 0 or high impedance, to x
// (28.12.2, lrm-2023.txt:55723). The bytecode twin
// (vpi-gate-delays-notif-bytecode.test) expects the same transitions.
// CHECK: 0 1
// The fall at 10 after 3, the turn-off at 20 after 4, the fall at 30 after 3.
// CHECK-NEXT: 13 0
// CHECK-NEXT: 24 1
// CHECK-NEXT: 33 0
// H at 40 and L at 50, each after 2.
// CHECK-NEXT: 42 1
// CHECK-NEXT: 52 x
// After the two-delay write: x to 0 at 60 after 6, a rise at 70 after 5, a
// fall at 80 after 6, and a turn-off at 90 after 5.
// CHECK-NEXT: 66 0
// CHECK-NEXT: 75 1
// CHECK-NEXT: 86 0
// CHECK-NEXT: 95 1
// CHECK-NOT: {{.}}

// The output's two polarity banks are two sites of the process that moves
// to bytecode (DIAG).
// DIAG: talos-vpi-gate-delays sites=2 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=0

`timescale 1ns / 1ns
module top;
  reg d = 0, en = 0;
  wire w;
  pullup (w);
  notif0 n(w, d, en);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  import "DPI-C" context function int put_gate_rise_fall(string name,
                                                         int rise, int fall);
  initial $monitor("%0t %b", $time, w);
  initial begin
    #1 if (put_gate_delays("top.n", 2, 3, 4) != 0) $fatal(1, "put");
    #9 d = 1;
    #10 en = 1;
    #10 en = 0;
    #10 begin d = 0; en = 1'bx; end
    #10 d = 1;
    #5 if (put_gate_rise_fall("top.n", 5, 6) != 0) $fatal(1, "put");
    #5 en = 0;
    #10 d = 0;
    #10 d = 1;
    #10 en = 1;
    #10 $finish;
  end
endmodule
