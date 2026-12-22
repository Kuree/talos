// RUN: not %talos --std=1800-2023 -DDIMENSIONS -emit-sim %s 2>&1 | FileCheck %s
// RUN: not %talos --std=1800-2023 -DDISABLE -emit-sim %s 2>&1 | FileCheck %s --check-prefix=DISABLE
// RUN: not %talos --std=1800-2023 -DCYCLIC -emit-sim %s 2>&1 | FileCheck %s
// REQUIRES: compiled-sampler

// The solver does not take these loops, and no search of every value is
// possible, so randomize() could return 0 although a solution exists (IEEE
// 1800-2023 18.6.1).
// CHECK: error: a foreach constraint over a dynamic array, queue or associative array with this body requires at most 2^20 values
// DISABLE: error: disable soft in a foreach constraint over a dynamic array, queue or associative array is not supported yet
module top;
  class C;
    int q[$] = '{3, 5}, m[$][$] = '{'{4, 9}, '{2}};
`ifdef DIMENSIONS
    rand int y;
    constraint c { foreach (m[i, j]) y > m[i][j]; }
`elsif DISABLE
    rand bit [3:0] y;
    constraint c { soft y > 3; foreach (q[i]) if (q[i] > 4) disable soft y; }
`else
    rand bit [3:0] y;
    randc bit [3:0] z;
    constraint c { foreach (q[i]) { y > q[i]; z > q[i]; } }
`endif
  endclass
  C c = new;
  initial void'(c.randomize());
endmodule
