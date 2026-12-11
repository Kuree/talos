// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-gate-delays-start.c -I%resource_dir/include -o %t.plugin.so
// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 --static-specialization=off %s %t.plugin.so -o %t.sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.sim > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): at the start of simulation, the
// beginning of time zero (lrm-2023.txt:74426), the plugin gives not g, a gate
// without a delay specification (zero delays, 28.16, lrm-2023.txt:56479),
// rise 3 and fall 5. Its first output, x to 1, takes the rise delay (Table
// 28-9, lrm-2023.txt:56495). At 20, while the output is steady, the plugin
// gives it delays of 1, which change no output by themselves; the next
// transition takes them. Without static specialization the default
// scheduler has no native plan, and both writes take the runtime route
// (DIAG). The eval, AOT and bytecode twins
// (vpi-gate-delays-start-{eval,aot,bytecode}.test) expect the same
// transitions.
// CHECK: 3 y=1
// CHECK-NEXT: 15 y=0
// CHECK-NEXT: 31 y=1
// CHECK-NOT: {{.}}

// DIAG: talos-vpi-gate-delays sites=1 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=0

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire y;
  not g(y, a);
  always @(y) $display("%0t y=%b", $time, y);
  initial begin
    #10 a = 1;
    #20 a = 0;
    #20 $finish;
  end
endmodule
