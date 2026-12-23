// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-next-sim-time-periodic.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=read %s %t.so -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s %t.so -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// The clock here belongs to a generated loop that enters no time slot with the
// runtime. A cbNextSimTime callback still runs as the next slot begins, before
// its events (IEEE 1800-2023 38.36.2, lrm-2023.txt:74377), whether an edge of
// the clock makes that slot, also a silent falling one, or something else (12):
// registered at startup, by the callback itself, by code the design calls at
// 25 and at the end of slot 45. A time without events gets no slot.
// CHECK: next t=5 clk=0 q=0
// CHECK-NEXT: next t=10 clk=1 q=1
// CHECK-NEXT: next t=12 clk=0 q=1
// CHECK-NEXT: next t=15 clk=0 q=1
// CHECK-NEXT: next t=30 clk=1 q=3
// CHECK-NEXT: next t=35 clk=0 q=3
// CHECK-NEXT: settled t=45 q=5
// CHECK-NEXT: next t=50 clk=1 q=5
// CHECK-NEXT: final q=7

// The loop keeps the clock: it is prepared again after each such slot, never
// refused.
// DIAG-NOT: talos-periodic-reject
// DIAG: periodic_preparations={{[1-9]}}

module top;
  timeunit 1ns; timeprecision 1ns;
  import "DPI-C" context function void ask_next();
  bit clk;
  int q = 0, late = 0;
  always #5 clk = !clk;
  always_ff @(posedge clk) begin
    q <= q + 1;
    if (q == 2) ask_next();
  end
  initial #12 late = 1;
  initial #72 $finish;
  final $display("final q=%0d", q);
endmodule
