// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 10.3.3 and 10.6.2 (lrm-2023.txt lines 15988-15993,
// 16007-16010 and 16488-16493). Release before and after propagation.
module top;
  timeunit 1ns;
  timeprecision 1ns;
  bit src, other;
  logic q;
  assign #5 q = src | other;
  bit held;
  logic waiting;
  assign #5 waiting = src;
  assign #5 held = src;
  wire net_part;
  logic var_part;
  assign #5 {net_part, var_part} = {src, src};

  int delay_ticks = 4;
  logic [1:0] data = 0, bus;
  assign #(delay_ticks) bus = data;

  always @(q) $display("q=%b at %0d", q, $time);
  always @(bus) $display("bus=%b at %0d", bus, $time);

  initial begin
    // The initial drive of 0 on a bit needs no transition. Release must
    // still recover that value.
    #1 force held = 1;
    force waiting = 1;
    #1 release held;
    release waiting;
    #1 $display("held=%b at %0d", held, $time);
    if (waiting !== 1'bx)
      $fatal(1, "four-state default lost before first update: %b", waiting);
    #3 force q = 0;
    delay_ticks = 5;
    #1 src = 1;
    data = 2'b01;
    #1 release q;
    #1 $display("early t=%0d q=%b pair=%b%b", $time, q, net_part, var_part);
    data = 2'b11; // Replace the entire pending vector, including bit 0.
    #1 other = 1; // Same RHS, keep the deadline at 12.
    delay_ticks = 2;
    #5 $display("long pulse pair=%b%b", net_part, var_part);
    other = 0;
    src = 0;
    data = 2'bxz;
    #2 src = 1; // Reject this two-tick low pulse.
    #5 src = 0;
    #1 force q = 1;
    #5 release q; // The fall matured at 27 under the force.
    #1 $display("end t=%0d q=%b", $time, q);
    $finish;
  end
endmodule

// CHECK: held=0 at 3
// CHECK-NEXT: bus=00 at 4
// CHECK-NEXT: q=0 at 5
// CHECK-NEXT: early t=9 q=0 pair=00
// CHECK-NEXT: q=1 at 12
// CHECK-NEXT: bus=11 at 14
// CHECK-NEXT: long pulse pair=11
// CHECK-NEXT: bus=xz at 17
// CHECK-NEXT: q=0 at 28
// CHECK-NEXT: end t=29 q=0
