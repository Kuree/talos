// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-pre-active-clock.c -I%resource_dir/include -o %t.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval --mlir-timing %s %t.so -o %t 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG --implicit-check-not=talos-vpi-sharing-revoked < %t.diag

// Each timer puts pulse immediately and schedules vclk in the same slot.
// The first vclk rise must wake the event OR and update the counter.
// The following falling edges wake the process twice in the same slot
// (IEEE 1800-2023 4.5, 9.4.2.1, 38.34, lrm-2023.txt:3771-3802,
// 14841-14846,73558-73565). The bytecode twin checks the same sequence.
// PLAN: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// DIAG: subscribers_examined={{[1-9][0-9]*}}
// CHECK: rise 5 11 0
// CHECK-NEXT: pulse 10 01 1
// CHECK-NEXT: fall 10 00 1
// CHECK-NEXT: done 2

module top;
  timeunit 1ns; timeprecision 1ns;
  bit pulse, vclk;
  int count;

  always_ff @(posedge vclk) count <= count + 1;
  initial begin
    #1 @(posedge vclk or negedge pulse);
    $display("rise %0t %b%b %0d", $time, pulse, vclk, count);
    @(negedge pulse);
    $display("pulse %0t %b%b %0d", $time, pulse, vclk, count);
    @(negedge vclk);
    $display("fall %0t %b%b %0d", $time, pulse, vclk, count);
  end
  initial #17 $finish;
  final $display("done %0d", count);
endmodule
