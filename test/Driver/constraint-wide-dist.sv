// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %s -o %t/test
// RUN: %t/test | FileCheck %s

// The decision diagram takes more than the 1 GiB after which trials solve
// other constraints. No trials draw a distribution (IEEE 1800-2023 18.5.3), so
// this one may take more. The runtime does this in the same way for both tiers.
class Packet;
  rand bit [15:0] a, c;
  constraint k {
    32'(a) * c < 3333;
    a dist { [0:5] := 2, [9:99] :/ 3 };
  }
endclass

module top;
  Packet p;
  initial begin
    p = new;
    // CHECK: solved 1, legal 1
    $write("solved %0d, ", p.randomize());
    $display("legal %0d", 32'(p.a) * p.c < 3333 &&
                          p.a inside {[0:5], [9:99]});
  end
endmodule
