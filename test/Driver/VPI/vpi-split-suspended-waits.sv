// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-split-suspended-waits.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full --mlir-timing %s %t.so -o %t.sim > %t.plan 2>&1
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim > %t.out 2> %t.diag && FileCheck %s < %t.out && FileCheck %s --check-prefix=MUTATION < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim +observe > %t.out 2> %t.diag && FileCheck %s < %t.out && FileCheck %s --check-prefix=OBSERVE < %t.out && FileCheck %s --check-prefix=LEASE < %t.diag

// Both waits are armed at time zero. The observation run acquires a Pre-NBA
// callback lease at time 8, before the put that wakes them at time 12.
// PLAN: talos eval assertion inputs: roots=1 forwarded=1
// MUTATION: talos-vpi-sharing-revoked time=12 shared-before=1
// LEASE: talos-vpi-sharing-revoked time=12 shared-before=0
// CHECK-DAG: process woke at 12
// CHECK-DAG: task woke at 12
// OBSERVE: observer read the put at 13
// CHECK: finished count=3

module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk, source;
  wire reset = source;
  bit [7:0] count;

  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  assert property (@(posedge clk) disable iff (reset) count < 2)
    else $fatal(1, "reset was not visible");
  // Its attempts last until the next tick, so the runtime watches `reset`.
  assert property (@(posedge clk) disable iff (reset) 1 |=> 1);

  always @(posedge reset)
    $display("process woke at %0d", $time);

  task automatic wait_for_reset;
    @(posedge reset);
    $display("task woke at %0d", $time);
  endtask

  initial wait_for_reset();

  initial begin
    #27 $display("finished count=%0d", count);
    $finish;
  end
endmodule
