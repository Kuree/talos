// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen
// RUN: %t.gen | FileCheck %s

// Stored charge reaching a delayed wire waits for the wire's delay before
// showing or passing on to downstream switches and paths (IEEE 1800-2023
// 6.6.4, 28.7, 28.16, 30.6). A pulse shorter than the wire delay is rejected
// with no downstream transitions.
// CHECK: 29 y=1 w=1
// CHECK-NEXT: 30 d=1 w=1
// CHECK-NEXT: 49 y=z w=z
// CHECK-NEXT: 50 d=z w=z
// CHECK-NEXT: done pulse_events=0
// CHECK-NOT: pulse

`timescale 1ns/1ns
module leaf(input wire e, c, output wire y, output wire d);
  trireg (large) s;
  assign s = e ? 1'b1 : 1'bz;
  wire #9 w;
  tranif1 (w, s, c);
  nmos (y, w, 1'b1);
  nmos #1 (d, w, 1'b1);
  specify (c *> y, d) = 4; endspecify
endmodule

module top;
  bit e = 1, c1 = 0, c2 = 0;
  wire y1, d1, y2, d2;
  leaf full(e, c1, y1, d1);
  leaf pulse(e, c2, y2, d2);
  int pulse_events = 0;

  always @(y1) if ($time > 10) $display("%0d y=%b w=%b", $time, y1, full.w);
  always @(d1) if ($time > 10) $display("%0d d=%b w=%b", $time, d1, full.w);
  always @(y2, d2) if ($time > 10) begin
    pulse_events++;
    $display("pulse %0d y=%b d=%b w=%b", $time, y2, d2, pulse.w);
  end

  initial begin
    #10 e = 0;
    #10 c1 = 1; c2 = 1;
    #6 c2 = 0;
    #14 c1 = 0;
    #20 $display("done pulse_events=%0d", pulse_events);
    $finish(0);
  end
endmodule
