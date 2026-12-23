// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %s -o %t/test
// RUN: %t/test | FileCheck %s

// One of 2^32 assignments satisfies the constraint, and its decision diagram
// exceeds the solver limit. The solutions are found by trials (IEEE 1800-2023
// 18.5.9). The runtime does this in the same way for both tiers.
class Factors;
  rand int unsigned x, y;
  constraint product { x * y == 6; }
endclass

module top;
  Factors f;
  int solved, right, odd;
  int unsigned last;
  initial begin
    f = new;
    repeat (40) begin
      solved += f.randomize();
      right += f.x * f.y == 6 && f.x != last;
      odd += f.x[0];
      last = f.x;
    end
    // CHECK: solved 40, right 40, both parities 1
    $display("solved %0d, right %0d, both parities %0d", solved, right,
             odd > 5 && odd < 35);
  end
endmodule
