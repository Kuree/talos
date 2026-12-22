// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s
// RUN: not talos -DQUEUE %s -o %t/queue 2>&1 | FileCheck %s --check-prefix=QUEUE

// If one operand of a set membership in a constraint is real, all operands are
// compared as real values, and each integral one is converted from its own
// type (IEEE 1800-2023 11.4.13, 11.8.2). Bits that are X or Z become zero
// (6.12.1).
module top;
  class C;
    rand bit [7:0] arrays;
    rand bit [5:0] values;
    rand bit signed [3:0] k, j;
    real r = -3.0, half = 0.5, r4 = -4.0;
    shortreal sr = -3.0, shalf = 0.5;
    int n = -3, two = 2;
    int f[1] = '{-3};
    int unsigned uf[1] = '{32'hfffffffd};
    byte nested[2][2] = '{'{1, 2}, '{3, -3}};
    logic signed [3:0] x[1] = '{4'sb110x};
    real reals[2] = '{-3.0, 2.5};
`ifdef QUEUE
    int q[$] = '{-3};
    // QUEUE: error: a dynamic array, queue or associative array is not supported in a set with real operands in a constraint
    constraint refused { arrays[0] == (r inside {q}); }
`endif
    constraint c {
      arrays[0] == (r inside {f});
      arrays[1] == (r inside {uf});
      arrays[2] == (r inside {nested});
      arrays[3] == (r4 inside {x});
      arrays[4] == (n inside {reals});
      arrays[5] == (sr inside {f});
      arrays[6] == (sr inside {uf});
      arrays[7] == (r inside {uf, f});
      values[0] == (half inside {1, 0});
      values[1] == (half inside {0.5, 2.5});
      values[2] == (half inside {[1:$]});
      values[3] == (half inside {[$:0.5], 7});
      values[4] == (shalf inside {two, [0.4:0.6]});
      values[5] == (two inside {[1.5:2.5]});
      k inside {[-2.5:-1.5], 9.0};
      !(j inside {[-7.5:6.5]});
      j != 7;
    }
  endclass

  C c = new;
  initial begin
    // CHECK: 1 10111101 111010 -2 -8
    $display("%0d %b %b %0d %0d", c.randomize(), c.arrays, c.values, c.k, c.j);
  end
endmodule
