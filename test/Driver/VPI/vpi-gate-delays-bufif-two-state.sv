// RUN: %target_clang %target_pic -c %S/Inputs/vpi-gate-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full --two-state -O3 %s %t.probe.o -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos --std=1800-2023 --top=top --vpi=full --two-state --execution-tier=bytecode -O3 %s %t.probe.o -o %t.bc.exe
// RUN: %t.bc.exe | FileCheck %s

// IEEE 1800-2023 38.32, 28.16 Table 28-9: with --two-state --vpi=full, a
// zero-delay bufif1 keeps both strength banks so vpi_put_delays applies its
// turn-off delay (6) rather than falling early at the fall delay (3).

`timescale 1ns/1ns
module top;
  bit en = 0;
  wire w;
  bufif1 t(w, 1'b1, en);
  import "DPI-C" context function int put_gate_delays(string name, int rise,
                                                      int fall, int turnoff);
  initial begin
    #1 $display("status %0d", put_gate_delays("top.t", 2, 3, 6));
    // CHECK: status 0
    #9 en = 1;
    #1 $display("t11 %b", w);
    // CHECK-NEXT: t11 0
    #2 $display("t13 %b", w);
    // CHECK-NEXT: t13 1
    #7 en = 0;
    #4 $display("t24 %b", w);
    // CHECK-NEXT: t24 1
    #3 $display("t27 %b", w);
    // CHECK-NEXT: t27 0
  end
endmodule
