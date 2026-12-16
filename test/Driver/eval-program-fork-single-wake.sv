// RUN: talos -O3 --native-scheduler=eval %s -o %t && %t | FileCheck %s

// A write while a spawned child is pending wakes the always through a runtime
// subscription, and the child's write then publishes through static fanout.
// The always was already woken by the first write, so it runs once in each
// time step (IEEE 1800-2023 9.4.2) and still wakes in the next one.
// CHECK: m 5 11
// CHECK-NEXT: p 5 11
// CHECK-NEXT: m 15 00
// CHECK-NEXT: p 15 00
// CHECK-NEXT: done
// CHECK-NOT: {{.}}

module top;
  bit r, q, mr, mq, g;
  initial begin
    #5 g = 1;
    #10 g = 0;
    #5 $display("done");
  end
  always @(g) begin
    fork mq = ~mq; join_none
    mr = ~mr;
  end
  always @(mr or mq) $display("m %0d %b%b", $time, mr, mq);
  always @(r or q) $display("p %0d %b%b", $time, r, q);
  program p;
    initial begin
      @(posedge g);
      fork q = 1; join_none
      r = 1;
      @(negedge g);
      fork q = 0; join_none
      r = 0;
      #10;
    end
  endprogram
endmodule
