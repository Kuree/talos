// REQUIRES: compiled-sampler, system-linux
// RUN: ulimit -v 4000000 && env MALLOC_ARENA_MAX=2 talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Comparing two random reals compiles in limited memory (IEEE 1800-2023 18.4).
module top;
  class Inner;
    rand real low;
  endclass
  class Outer;
    rand Inner inner;
    rand real value, floor, below;
    constraint c {
      value > inner.low;
      value inside {[0.0:100.0]};
      inner.low inside {[1.0:2.0]};
      floor inside {[-2.0:-1.0]};
      below < floor;
      below >= -3.0;
    }
    function new; inner = new; endfunction
  endclass
  Outer object = new;
  int good;
  initial begin
    repeat (5)
      good += object.randomize() && object.value > object.inner.low &&
              object.value <= 100.0 && object.inner.low >= 1.0 &&
              object.inner.low <= 2.0 && object.floor >= -2.0 &&
              object.floor <= -1.0 && object.below < object.floor &&
              object.below >= -3.0;
    $display("good %0d", good);
  end
endmodule

// CHECK: good 5
