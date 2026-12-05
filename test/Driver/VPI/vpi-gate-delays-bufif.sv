// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 %s %t.probe.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 38.32: vpi_put_delays gives rise, fall and turn-off delays
// to bufif1 t, which has no delay specification (zero delays, 28.16). Each
// output transition takes the delay Table 28-9 selects; an unknown control
// drives H (Table 28-5), which takes the delay of a transition to x, the
// smallest (28.6, 28.16). The bytecode twin
// (vpi-gate-delays-bufif-bytecode.test) expects the same transitions.
// CHECK: 0 z
// CHECK-NEXT: 13 0
// CHECK-NEXT: 22 1
// CHECK-NEXT: 34 z
// CHECK-NEXT: 42 x
// CHECK-NOT: {{.}}

`timescale 1ns / 1ns
module top;
  reg a = 0, en = 0;
  wire w;
  bufif1 t(w, a, en);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  initial $monitor("%0t %b", $time, w);
  initial begin
    #1 if (put_gate_delays("top.t", 2, 3, 4) != 0) $fatal(1, "put");
    #9 en = 1;
    #10 a = 1;
    #10 en = 0;
    #10 en = 1'bx;
    #10 $finish;
  end
endmodule
