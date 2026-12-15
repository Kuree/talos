// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 24.3.1: once a program process starts a thread, all its
// later blocking statements are scheduled in the Reactive region. A module
// thread that disables a block of a program thread makes that thread go on
// after the block there, after the Active and NBA regions of the time step,
// so it sees the nonblocking update of that step.

// CHECK: 5 m
// CHECK-NEXT: 5 m nba 1
// CHECK-NEXT: 5 p 1
module top;
  bit q;
  initial begin
    begin : nb
      #100;
    end
    q <= 1;
    $display("%0d m", $time);
  end
  always @(q) $display("%0d m nba %b", $time, q);
  initial #5 begin
    disable p.pb;
    disable nb;
  end
  program p;
    initial begin
      begin : pb
        #100;
      end
      $display("%0d p %b", $time, top.q);
      #1;
    end
  endprogram
endmodule
