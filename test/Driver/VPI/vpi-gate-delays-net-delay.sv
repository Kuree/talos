// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 --static-specialization=off %s %t.probe.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): at 1 vpi_put_delays gives not
// g, a gate without a delay specification (zero delays, 28.16,
// lrm-2023.txt:56479), rise 2 and fall 3. Its output net y has a delay of its
// own, 4, which a driver change takes on its way to the net (28.16,
// lrm-2023.txt:56476). The first output, before the write, takes only the
// net's delay; each later one takes the gate's delay for its transition
// (Table 28-9, lrm-2023.txt:56495) and then the net's. Without static
// specialization the default scheduler has no native plan, and the write
// takes the runtime route (DIAG). The bytecode twin is
// vpi-gate-delays-net-delay-bytecode.test.
// CHECK: 4 y=1
// CHECK-NEXT: 17 y=0
// CHECK-NEXT: 36 y=1
// CHECK-NOT: {{.}}

// DIAG: talos-vpi-gate-delays sites=1 written=1 route=runtime moved_functions=1 moved_processes=1 site_stores={{[1-9][0-9]*}} deoptimized=0

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire #4 y;
  not g(y, a);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  always @(y) $display("%0t y=%b", $time, y);
  initial begin
    #1 if (put_gate_delays("top.g", 2, 3, 5) != 0) $fatal(1, "put");
    #9 a = 1;
    #20 a = 0;
    #20 $finish;
  end
endmodule
