// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/native-eval-region-kernel-watch.c -I%resource_dir/include -o %t.plugin.so
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 --native-scheduler=eval %s %t.plugin.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// The two buf gates (IEEE 1800-2023 28.5, lrm-2023.txt:55198) fuse into one
// region kernel. A VPI application is linked, so under --vpi=read the kernel
// guards its state accesses for the runtime's routes, and the eval plan's
// generated evaluator runs only the clean copy of the kernel's eval body
// while its owner is clean. The application starts watching y at 20 (38.36.2,
// lrm-2023.txt:74378) with a value change callback (38.36.1,
// lrm-2023.txt:74040), which then runs on each change of y. The bytecode twin
// (native-eval-region-kernel-watch-bytecode.test) expects the same output, and
// the full twin (native-eval-region-kernel-watch-full.test) the same under
// --vpi=full.
// CHECK: 0 y=0
// CHECK-NEXT: 10 y=1
// CHECK-NEXT: watching y
// CHECK-NEXT: cb y=0 at 30
// CHECK-NEXT: 30 y=0
// CHECK-NEXT: cb y=1 at 40
// CHECK-NEXT: 40 y=1
// CHECK-NOT: {{.}}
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
    #20 a = 0;
    #10 a = 1;
    #10 $finish;
  end
endmodule
