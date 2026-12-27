// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-first-mutation-split.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full --mlir-timing %s %t.so -o %t.sim > %t.plan 2>&1
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +startup > %t.out 2> %t.diag && FileCheck %s --check-prefix=START < %t.out && FileCheck %s --check-prefix=START-SHARED < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +readwrite > %t.out 2> %t.diag && FileCheck %s --check-prefix=RW < %t.out && FileCheck %s --check-prefix=RW-SPLIT < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +force > %t.out 2> %t.diag && FileCheck %s --check-prefix=FORCE < %t.out && FileCheck %s --check-prefix=FORCE-SPLIT < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +part > %t.out 2> %t.diag && FileCheck %s --check-prefix=PART < %t.out && FileCheck %s --check-prefix=PART-SPLIT < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +inertial > %t.out 2> %t.diag && FileCheck %s --check-prefix=INERTIAL < %t.out && FileCheck %s --check-prefix=INERTIAL-SPLIT < %t.diag

// The disable condition reads the current net value (IEEE 1800-2023 16.12,
// lrm-2023.txt:28807-28829). Inertial scheduling revokes
// sharing at enqueue, before the update lands (38.34, lrm-2023.txt:73552-73560).
// PLAN: talos eval runtime-calendar eligibility: island=1 exact=1 observers=1 {{.*}} eligible=1
// PLAN: talos eval assertion inputs: roots=1 forwarded=1

// START-NOT: assertion
// START: startup
// START-NEXT: assertion failed at 5
// START-NEXT: assertion failed at 15
// START-NEXT: assertion failed at 35
// START-NEXT: assertion failed at 45
// START-NEXT: finished count=5 pending=1
// START-NOT: assertion
// A put before the first process keeps the shared image (38.36.3,
// lrm-2023.txt:74426).
// START-SHARED-NOT: talos-vpi-sharing-revoked

// The original slot's NBA has committed when this callback runs. The HDL
// delayed NBA is already queued for time 16.
// RW: assertion passed at 5
// RW-NEXT: read-write with NBA pending
// RW-NEXT: assertion failed at 35
// RW-NEXT: assertion failed at 45
// RW-NEXT: finished count=5 pending=1
// RW-NOT: assertion
// RW-SPLIT: talos-vpi-sharing-revoked time=15 shared-before=1
// RW-SPLIT-NOT: talos-vpi-sharing-revoked

// FORCE: assertion passed at 5
// FORCE-NEXT: released reset=4
// FORCE-NEXT: assertion failed at 35
// FORCE-NEXT: assertion failed at 45
// FORCE-NEXT: finished count=5 pending=1
// FORCE-NOT: assertion
// FORCE-SPLIT: talos-vpi-sharing-revoked time=12 shared-before=1
// FORCE-SPLIT-NOT: talos-vpi-sharing-revoked

// PART: assertion passed at 5
// PART-NEXT: part-select reset=7
// PART-NEXT: assertion failed at 35
// PART-NEXT: assertion failed at 45
// PART-NEXT: finished count=5 pending=1
// PART-NOT: assertion
// PART-SPLIT: talos-vpi-sharing-revoked time=12 shared-before=1
// PART-SPLIT-NOT: talos-vpi-sharing-revoked

// INERTIAL: assertion passed at 5
// INERTIAL-NEXT: inertial enqueued
// INERTIAL-NEXT: assertion failed at 35
// INERTIAL-NEXT: assertion failed at 45
// INERTIAL-NEXT: finished count=5 pending=1
// INERTIAL-NOT: assertion
// INERTIAL-SPLIT: talos-vpi-sharing-revoked time=7 shared-before=1
// INERTIAL-SPLIT-NOT: talos-vpi-sharing-revoked

module selected_port(input var logic [1:0] view);
  timeunit 1ns;
  timeprecision 1ns;
endmodule

module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk, pending, startup_fail;
  bit [2:0] source = 4;
  wire [2:0] reset = source;
  bit [7:0] count;
  selected_port selection(reset[1:0]);

  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  initial #12 pending <= #4 1;

  assert property (@(posedge clk) disable iff (reset[1:0] != 0)
                   count < 2 && !startup_fail)
    $display("assertion passed at %0d", $time);
    else $display("assertion failed at %0d", $time);
  // Its attempts last until the next tick, so the runtime watches `reset`.
  assert property (@(posedge clk) disable iff (reset[1:0] != 0) 1 |=> 1);

  initial begin
    #20 source = 7;
    #10 source = 0;
    #19 $display("finished count=%0d pending=%0b", count, pending);
    $finish;
  end
endmodule
