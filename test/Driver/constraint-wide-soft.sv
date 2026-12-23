// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %s -o %t/test
// RUN: %t/test | FileCheck %s

// The decision diagram of the hard constraints exceeds the solver limit. The
// soft ones are still kept or dropped by priority, the last one first (IEEE
// 1800-2023 18.5.13.1). The runtime does this in the same way for both tiers.
class Packet;
  rand bit [15:0] a, c;
  rand bit [5:0] q[4];
  constraint hard {
    32'(a) * c < 333;
    c % 5 == 3;
    q.sum() with (int'(item)) == 25;
  }
  constraint preferred {
    soft a > c;
    soft a < 9;
    soft c > 9000;
  }
endclass

module top;
  Packet p;
  int solved, legal, kept, dropped;
  initial begin
    p = new;
    repeat (3) begin
      solved += p.randomize();
      legal += 32'(p.a) * p.c < 333 && p.c % 5 == 3 &&
               p.q.sum() with (int'(item)) == 25;
      kept += p.c > 9000 && p.a < 9;
      dropped += p.a <= p.c;
    end
    // CHECK: solved 3, legal 3, kept 3, dropped 3
    $display("solved %0d, legal %0d, kept %0d, dropped %0d", solved, legal,
             kept, dropped);
  end
endmodule
