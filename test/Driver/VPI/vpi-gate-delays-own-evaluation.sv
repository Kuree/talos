// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O1 --native-scheduler=generic %s %t.probe.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 38.32 (lrm-2023.txt:73304): the gate's own input expression
// calls a context import (35.5.3, lrm-2023.txt:64213) that gives the gate
// rise and fall delays 5 the first time `a` rises. The drive that follows in
// the same evaluation schedules with them (28.16, lrm-2023.txt:56470), so the
// first rise of `y` is at 15, not 10, and its fall at 35. The generic
// native scheduler chooses the gate's code before the call: without delay
// cells its native drive would ignore the put and rise at 10. The bytecode
// twin (vpi-gate-delays-own-evaluation-bytecode.test) expects the same.
// CHECK: 0 0
// CHECK-NEXT: 15 1
// CHECK-NEXT: 35 0
// CHECK-NOT: {{.}}

`timescale 1ns / 1ns
module top;
  reg a = 0;
  wire y;
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  function automatic logic sample(logic v);
    if (v && put_gate_delays("top.g", 5, 5, 5) != 0)
      $fatal(1, "put");
    return v;
  endfunction
  buf g(y, sample(a));
  initial $monitor("%0t %b", $time, y);
  initial begin
    #10 a = 1;
    #20 a = 0;
    #20 $finish(0);
  end
endmodule
