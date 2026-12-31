// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --native-scheduler=generic --std=1800-2023 --top=top --vpi=full -O1 %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): vpi_put_delays gives and g,
// which has no delay specification (zero delays, 28.16, lrm-2023.txt:56479),
// rise 2 and fall 7. Talos applies to gate delays the rules of a continuous
// assignment's delay for an input change before the scheduled change
// propagates (10.3.3, lrm-2023.txt:15960). At 10 `a` falls and schedules y's
// fall for 17. At 12 `b` falls too: the new value equals the scheduled one,
// which keeps its time, so y falls at 17, not 19. At 30 `a` falls again,
// scheduling a fall for 37, and at 33 rises: the new value differs from the
// scheduled one, which is descheduled, and equals y, so nothing is scheduled
// and y stays 1. The bytecode twin (vpi-gate-delays-pending-bytecode.test)
// expects the same transitions.
// CHECK: 0 1
// CHECK-NEXT: 17 0
// CHECK-NEXT: 24 1
// CHECK-NOT: {{.}}

// The process driving g moves to bytecode (DIAG).
// DIAG: talos-vpi-gate-delays sites=1 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=0

`timescale 1ns / 1ns
module top;
  reg a = 1, b = 1;
  wire y;
  and g(y, a, b);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  initial $monitor("%0t %b", $time, y);
  initial begin
    #1 if (put_gate_delays("top.g", 2, 7, 2) != 0) $fatal(1, "put");
    #9 a = 0;
    #2 b = 0;
    #10 begin a = 1; b = 1; end
    #8 a = 0;
    #3 a = 1;
    #10 $finish;
  end
endmodule
