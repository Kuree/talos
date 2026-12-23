// RUN: talos --execution-tier=bytecode -O1 %s -o %t
// RUN: ulimit -v 1000000 && %t | FileCheck %s
// REQUIRES: system-linux

// An integral bound of a real value converts to real, and one of a shortreal
// value to shortreal (IEEE 1800-2023 11.3.1, 18.3). The solver compares with it as
// fast as with a real one, also where the bound is a constant. The runtime does
// this in the same way for both tiers.
module top;
  class C;
    rand real r, s, t;
    rand shortreal f, g;
    int low = -4;
    constraint k {
      r < 5; r > -3;
      s inside {-1, [2:3]};
      t < 10; t > low;
      f inside {[shortreal'(0.1):shortreal'(0.2)], 7};
      g == 16777217; // Which is 16777216 as a shortreal.
    }
  endclass
  C c = new;
  int bad;
  initial begin
    repeat (20)
      if (!c.randomize() || c.r >= 5.0 || c.r <= -3.0 || c.t >= 10.0 ||
          c.t <= -4.0 || !(c.s == -1.0 || (c.s >= 2.0 && c.s <= 3.0)) ||
          !(c.f == 7.0 || (c.f >= shortreal'(0.1) && c.f <= shortreal'(0.2))) ||
          c.g != 16777216.0)
        bad++;
    $display("bad %0d", bad);
  end
endmodule

// CHECK: bad 0
