// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A real value may have a distribution: each item has its weight, and a value in
// a range is as likely as any other one in it (IEEE 1800-2023 18.5.3).
module top;
  class W;
    rand real r, p, t, u, v;
    rand shortreal f;
    rand bit g;
    int w0 = 3;
    real lo = 1.0, hi = 2.0;
    parameter real P = 0.5;
    constraint c {
      r dist {[3.2:3.4] :/ 13, [4.5:5.5] :/ 7};
      f dist {[-1.5:-0.5] :/ w0, 2.5 := 1, 3 := 0};
      p dist {[0.0:1.0] :/ 1, [P * 18:10] :/ 1, default :/ 2};
      p inside {[-100.0:100.0]};
      t dist {[lo:hi] :/ 4};
      if (g) u dist {[10.0 +/- 1.0] :/ 3, 20.0 := 1}; else u == 0.0;
      soft v dist {1.0 := 1, 2.0 := 1};
    }
  endclass
  W w = new;
  int bad, low, n[7];
  function automatic bit near(int count, int expected);
    return count > expected - 25 && count < expected + 25;
  endfunction
  function automatic bit between(real x, real a, real b);
    return x >= a && x <= b;
  endfunction
  initial begin
    repeat (100) begin
      if (!w.randomize()) bad++;
      if (between(w.r, 3.2, 3.4)) n[0]++;
      else if (between(w.r, 4.5, 5.5)) low += w.r < 5.0; else bad++;
      if (between(w.f, -1.5, -0.5)) n[1]++; else if (w.f != 2.5) bad++;
      if (between(w.p, 0.0, 1.0)) n[2]++; else if (between(w.p, 9.0, 10.0)) n[3]++;
      if (!between(w.t, 1.0, 2.0)) bad++;
      if (w.g ? !between(w.u, 9.0, 11.0) && w.u != 20.0 : w.u != 0.0) bad++;
      if (w.v == 1.0) n[4]++; else if (w.v != 2.0) bad++;
    end
    $display("bad %0d", bad);
    $display("weights %b %b %b %b %b", near(n[0], 65), near(n[1], 75),
             near(n[2], 25), near(n[3], 25), near(n[4], 50));
    $display("spread %b", low > 4 && low < 32);
    // Weights do not make a call fail, but values outside of the items do.
    if (w.randomize() with { r > 4.0; v == 5.0; })
      $display("%b %0.1f", between(w.r, 4.5, 5.5), w.v);
    if (!w.randomize() with { r > 6.0; }) $display("no solution");
  end
endmodule

// CHECK: bad 0
// CHECK-NEXT: weights 1 1 1 1 1
// CHECK-NEXT: spread 1
// CHECK-NEXT: 1 5.0
// CHECK-NEXT: no solution
