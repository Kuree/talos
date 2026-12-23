// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A ref port may be connected to an element that any constant expression
// selects, such as a parameter or a genvar (IEEE 1800-2023 11.2.1, 23.3.3.2).
module leaf(ref logic [7:0] r);
  initial #1 r = r + 8'h10;
endmodule

module top;
  parameter int P = 1;
  parameter int N = -1;
  typedef enum int {E0, E1, E2} index;
  function automatic int previous(int value);
    return value - 1;
  endfunction
  logic [7:0] a[4] = '{1, 2, 3, 4};
  logic [7:0] b[2][-1:1] = '{default: 0};
  logic [7:0] c[3:1] = '{1, 2, 3};
  struct { logic [7:0] x[2]; } s[2] = '{default: 0};
  logic [7:0] g[6] = '{default: 0};
  leaf parameter_(a[P]);
  leaf sum(a[P + 1]);
  leaf enumerator(a[E0]);
  leaf nested(b[P][N]);
  leaf call(c[previous(3)]);
  leaf member(s[P].x[P - 1]);
  for (genvar i = 0; i < 3; i++) begin : each
    leaf element(g[2 * i + 1]);
  end
  initial #2 $display("%p %p %p %p %p", a, b, c, s, g);
endmodule

// CHECK: '{17, 18, 19, 4} '{'{0, 0, 0}, '{16, 0, 0}} '{1, 18, 3} '{'{x:'{0, 0}}, '{x:'{16, 0}}} '{0, 16, 0, 16, 0, 16}
