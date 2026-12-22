// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A process that waits for the value of a randomize() call of an array of rand
// handles, or whose sensitivity includes what the call reads, runs again when
// one of the values the constraints read changes
// (IEEE 1800-2023 9.2.2.2.1, 9.4.2, 9.4.2.2, 9.4.3).
module top;
  class Item;
    rand bit [3:0] v;
  endclass
  class Wide extends Item;
    rand bit w;
  endclass
  class Holder;
    rand Item m[2];
    function new;
      m[0] = new;
    endfunction
  endclass
  class State;
    int t = 5;
  endclass
  Holder comb = new, star = new, called = new, waits = new, edges = new;
  State state = new;
  bit [3:0] q[$] = '{1, 2};
  int n = 0, okComb, okStar, okCalled;
  bit clk;
  function automatic int f(Holder h);
    return h.randomize() with { m[0].v == q[1]; };
  endfunction
  always_comb okComb = comb.randomize() with { m[0].v == q[1]; };
  always @* okStar = star.randomize() with { m[0].v == state.t + n; };
  always_comb okCalled = f(called);
  initial begin
    wait (waits.randomize() with { m[0].v == n; n == 1; });
    // CHECK: wait 1 at 1
    $display("wait %0d at %0t", waits.m[0].v, $time);
    @(posedge clk iff edges.randomize() with { m[0].v == n; n > 1; });
    // CHECK-NEXT: clock 2 at 5
    $display("clock %0d at %0t", edges.m[0].v, $time);
  end
  initial begin
    #1 q[1] = 7;
    state.t = 8;
    n = 1;
    #1 clk = 1;
    #1 clk = 0;
    n = 2;
    #2 clk = 1;
    // CHECK-NEXT: comb 1 7 star 1 10 called 1 7
    #1 $display("comb %0d %0d star %0d %0d called %0d %0d", okComb,
                comb.m[0].v, okStar, star.m[0].v, okCalled, called.m[0].v);
  end
endmodule
