// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 10.3.3 and 28.16 (lrm-2023.txt:15960–15993,
// 16007–16010,56470–56491). Sample delays at transitions and keep the chosen
// time for a pending update. A shorter input pulse cancels the pending rise.
module top;
  timeunit 1ns;
  timeprecision 1ns;

  int rise = 2, fall = 3, turnoff = 6;
  bit source = 0, enable = 1;
  wire continuous_value, gated_value;
  wire #(rise) declaration_assignment = source;
  wire #(rise) delayed_net;

  assign #(rise) continuous_value = source;
  assign delayed_net = source;
  bufif1 #(rise, fall, turnoff) gate(gated_value, source, enable);

  time last_continuous, last_gate, last_assignment, last_net;
  always @(continuous_value) last_continuous = $time;
  always @(gated_value) last_gate = $time;
  always @(declaration_assignment) last_assignment = $time;
  always @(delayed_net) last_net = $time;

  task sample;
    $display("t=%0d values=%b%b%b%b last=%0d,%0d,%0d,%0d", $time,
             continuous_value, gated_value, declaration_assignment, delayed_net,
             last_continuous, last_gate, last_assignment, last_net);
  endtask

  initial begin
    #4 sample();
    rise = 4;
    #1 source = 1;
    #1 rise = 1;
    #2 sample();
    #2 sample();
    fall = 4;
    source = 0;
    #1 fall = 1;
    #2 sample();
    #2 sample();
    rise = 4;
    source = 1;
    #2 source = 0;
    #3 sample();
    enable = 0;
    #1 turnoff = 1;
    #4 sample();
    #2 sample();
    $finish;
  end
endmodule

// CHECK: t=4 values=0000 last=2,3,2,2
// CHECK-NEXT: t=8 values=0000 last=2,3,2,2
// CHECK-NEXT: t=10 values=1111 last=9,9,9,9
// CHECK-NEXT: t=13 values=0100 last=11,9,11,11
// CHECK-NEXT: t=15 values=0000 last=11,14,11,11
// CHECK-NEXT: t=20 values=0000 last=11,14,11,11
// CHECK-NEXT: t=25 values=0000 last=11,14,11,11
// CHECK-NEXT: t=27 values=0z00 last=11,26,11,11
