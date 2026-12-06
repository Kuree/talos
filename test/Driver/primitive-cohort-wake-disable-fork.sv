// RUN: talos --vpi=off -O1 --native-scheduler=eval %s -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// Two chained buf gates (IEEE 1800-2023 28.5, lrm-2023.txt:55198) with no
// delay (28.16, lrm-2023.txt:56479) fuse into one region kernel. Until 20 the
// eval plan runs its direct activation, which never writes the kernel's
// frame. The fork at 20 moves the rest of the run to the runtime, which
// resumes the kernel itself, even though disable fork terminates the forked
// process at once (9.6.3, lrm-2023.txt:15579). Each wake must evaluate the
// gates against the current inputs, so y follows every change of a; a wake
// that compared the inputs with values the kernel saved on its own last run
// would see no change and miss the transitions at 20 and 30. The bytecode
// twin (primitive-cohort-wake-disable-fork-bytecode.test) expects the same
// transitions.
// CHECK: 0 y=0
// CHECK-NEXT: 10 y=1
// CHECK-NEXT: 20 y=0
// CHECK-NEXT: 30 y=1
// CHECK-NEXT: 40 y=0
// CHECK-NOT: never
// DIAG: talos-signal-diagnostics {{.*}} eval_dispatches={{[1-9][0-9]*}}

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire mid, y;
  buf first(mid, a);
  buf second(y, mid);
  always @(y) $display("%0t y=%b", $time, y);
  initial begin
    #10 a = 1;
    #10 fork #100 $display("never"); join_none
    disable fork;
    a = 0;
    #10 a = 1;
    #10 a = 0;
    #10 $finish;
  end
endmodule
