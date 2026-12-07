// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 28.16.2 (lrm-2023.txt:56614–56620,56645–56651).
// Sample the decay when the net enters the capacitive state.
module top;
  timeunit 1ns;
  timeprecision 1ns;
  int rise = 2, fall = 3, decay = 5;
  bit enable = 1;
  trireg #(rise, fall, decay) held;
  assign held = enable ? 1'b1 : 1'bz;

  time last;
  always @(held) last = $time;
  initial begin
    #4;
    if (held !== 1'b1 || last != 2) $fatal(1, "rise %b t=%0d", held, last);
    enable = 0;
    #1 decay = 1;
    #3;
    if (held !== 1'b1 || last != 2) $fatal(1, "held %b t=%0d", held, last);
    #2;
    if (held !== 1'bx || last != 9) $fatal(1, "decay %b t=%0d", held, last);
    $display("decay t=%0d", last);
    $finish;
  end
endmodule

// CHECK: decay t=9
