// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: not --status=19 %t/native 2> %t/errors | FileCheck %s
// RUN: FileCheck %s --check-prefix=ERROR --implicit-check-not=error: < %t/errors
// ERROR: random-state-membership.sv:[[@LINE+30]]:20: error: constraint state contains X or Z
// ERROR-NEXT: random-state-membership.sv:[[@LINE+29]]:{{[0-9]+}}: error: constraint state contains X or Z
// ERROR-NEXT: random-state-membership.sv:[[@LINE+49]]:33: error: constraint state contains X or Z
// REQUIRES: compiled-sampler

// An inside constraint takes a queue or dynamic array that randomize() does not
// change also for an expression, for a variable of another width than the
// elements, and in a foreach. The sign extends as in an equality (IEEE
// 1800-2023 11.4.13, 18.5.7.1). An X or Z bit of an element is an error, also
// if another element matches (18.3).
module top;
  class Holder;
    logic [3:0] v[$];
  endclass
  class Narrow;
    rand bit [5:0] x;
    int q[$] = '{3, 7, 100, -1, 63, 67};
    constraint c { x inside {q}; }
  endclass
  class Sum;
    rand bit [3:0] a, b;
    rand bit [70:0] w;
    int q[$] = '{30, 0};
    bit [70:0] v[] = '{71'h7f_ffff_ffff_ffff_fff0, 71'h1};
    constraint c { a + b inside {q}; w + 71'd1 inside {v}; }
  endclass
  class Logic;
    rand bit [3:0] outside;
    rand bit [4:0] member;
    logic [3:0] q[$] = '{4'b1100, 4'b0010};
    constraint c { member inside {q}; !(outside inside {q}); }
  endclass
  class Loop;
    rand bit [70:0] y[3];
    bit [70:0] rows[3][$];
    int selected[$] = '{2, 0};
    constraint c {
      foreach (selected[i]) y[selected[i]] inside {rows[selected[i]]};
    }
  endclass
  class Signs;
    rand int s;
    rand int unsigned u;
    rand bit signed [3:0] n;
    byte q[$] = '{-3, 5};
    constraint c { s inside {q}; u inside {q}; n inside {q}; }
  endclass
  // A random variable that has X and Z bits outside of randomize().
  class FourState;
    rand logic [3:0] x;
    Holder h;
    constraint c { h != null -> x inside {h.v}; }
  endclass

  Narrow narrow = new;
  Sum sum = new;
  Logic four_state = new;
  Loop loop = new;
  Signs signs = new;
  FourState four = new;
  bit [63:0] seen, other;
  int failed;
  initial begin
    repeat (200) begin
      failed += !narrow.randomize();
      seen[narrow.x] = 1;
    end
    // CHECK: narrow 8000000000000088
    $display("narrow %h", seen);
    narrow.q = '{100, -1};
    // CHECK: narrow none 0
    $display("narrow none %0d", narrow.randomize());
    narrow.q = {};
    // CHECK: narrow empty 0
    $display("narrow empty %0d", narrow.randomize());

    repeat (40) begin
      failed += !sum.randomize();
      if (!(sum.a + sum.b inside {0, 30}) ||
          !(sum.w inside {71'h7f_ffff_ffff_ffff_ffef, 71'h0}))
        failed++;
    end

    seen = 0;
    repeat (400) begin
      failed += !four_state.randomize();
      seen[four_state.member] = 1;
      other[four_state.outside] = 1;
    end
    // CHECK: logic 1004 effb
    $display("logic %0h %0h", seen, other);
    four_state.q[1] = 4'b0z1z;
    // CHECK: logic unknown 0 0
    $write("logic unknown %0d", four_state.randomize());
    $display(" %0d", four_state.randomize());

    loop.rows[0] = '{71'h1, 71'h40_0000_0000_0000_0000};
    loop.rows[2] = '{71'h5};
    seen = 0;
    repeat (60) begin
      failed += !loop.randomize();
      if (loop.y[2] != 5 ||
          !(loop.y[0] inside {71'h1, 71'h40_0000_0000_0000_0000}))
        failed++;
      seen[loop.y[0] == 1] = 1;
    end
    // CHECK: loop 3
    $display("loop %0h", seen);
    loop.selected.push_back(1);
    // CHECK: loop empty 0
    $display("loop empty %0d", loop.randomize());

    seen = 0;
    repeat (80) begin
      failed += !signs.randomize();
      if (!(signs.s == -3 || signs.s == 5) ||
          !(signs.u == 253 || signs.u == 5) ||
          !(signs.n == -3 || signs.n == 5))
        failed++;
      seen[signs.s == 5] = 1;
      seen[2 + (signs.u == 5)] = 1;
      seen[4 + (signs.n == 5)] = 1;
    end
    // CHECK: signs 3f
    $display("signs %0h", seen);

    // CHECK: four null 1
    $display("four null %0d", four.randomize());
    four.h = new;
    four.h.v = '{4'b1x00, 4'd3};
    // CHECK: four unknown 0
    $display("four unknown %0d", four.randomize());
    four.h.v[0] = 4'b1100;
    seen = 0;
    repeat (100) begin
      failed += !four.randomize();
      seen[four.x] = 1;
    end
    // CHECK: four 1008
    $display("four %0h", seen);
    // CHECK: failed 0
    $display("failed %0d", failed);
  end
endmodule
