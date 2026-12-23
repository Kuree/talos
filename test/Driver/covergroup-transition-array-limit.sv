// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: not %t 2>&1 | FileCheck %s

// IEEE 1800-2023 19.5.2: each repetition of an item with 16 values multiplies
// the transitions by 16, so this short declaration asks for 16777216 bins. That
// is refused before any of them takes memory.
module covergroup_transition_array_limit;
  bit [3:0] x;
  covergroup cg;
    coverpoint x { bins b[] = ([0:15] [*6]); }
  endgroup
  cg c;
  initial begin
    $display("start");
    c = new;
    $display("constructed");
  end
endmodule

// CHECK-NOT: constructed
// CHECK: error: transition bin array 'b' expands to more than 262144 bins
// CHECK-NOT: constructed
