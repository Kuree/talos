// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-gate-delays-watch.c -I%resource_dir/include -o %t.plugin.so
// RUN: talos --native-scheduler=generic --std=1800-2023 --top=top --vpi=full -O1 %s %t.plugin.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.36.1 (lrm-2023.txt:74040): a value change callback on
// mid, the first output of second, runs when second's drive changes it, and
// gives second, a gate without a delay specification (zero delays, 28.16,
// lrm-2023.txt:56479), rise and fall delays 5 (38.32, lrm-2023.txt:73304).
// second's drive of its other output y follows in the same activation and
// schedules with them: y rises at 15, not 10. The bytecode twin
// (vpi-gate-delays-watch-outputs-bytecode.test) expects the same.
// CHECK: 0 a=0 mid=0 y=0
// CHECK-NEXT: 10 a=1 mid=1 y=0
// CHECK-NEXT: 15 a=1 mid=1 y=1
// CHECK-NEXT: 30 a=0 mid=1 y=1
// CHECK-NEXT: 35 a=0 mid=0 y=0
// CHECK-NOT: {{.}}

// The watch moves second's process to bytecode before the put.
// DIAG: talos-vpi-gate-delays sites=2 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores=3 deoptimized=0

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire mid, y;
  buf second(mid, y, a);
  initial $monitor("%0t a=%b mid=%b y=%b", $time, a, mid, y);
  initial begin
    #10 a = 1;
    #20 a = 0;
    #20 $finish(0);
  end
endmodule
