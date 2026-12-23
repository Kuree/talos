// RUN: talos --execution-tier=bytecode -O1 %s -o %t
// RUN: %t | FileCheck %s

// The same seed gives the same values whatever calls came before (IEEE 1800-2023
// 18.14). Either relation fits the memory of the solver, but both together do not,
// and the second call has the first one from a cache. The runtime does this in the
// same way for both tiers.
class Packet;
  rand bit [15:0] b;
  rand bit [7:0] c;
  rand bit [11:0] d;
  constraint k {
    b % 5 == 3;
    32'(d) * c < 126;
  }
endclass

module top;
  Packet packet;
  initial
    repeat (2) begin
      packet = new;
      packet.srandom(9);
      $display("%0d: %0d %0d %0d", packet.randomize(), packet.b, packet.c,
               packet.d);
    end
endmodule

// CHECK: 1: [[VALUES:[0-9]+ [0-9]+ [0-9]+]]
// CHECK-NEXT: 1: [[VALUES]]{{$}}
