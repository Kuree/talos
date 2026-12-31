// RUN: talos -O0 --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// Only a contributes to the inferred lists of these four blocks.

class N;
  int v;
  int q[$];
endclass

class M;
  N n = new;
endclass

module top;
  N c = new, d = new, f = new;
  M m = new;
  int a, h1, h2, h3, h4, y;
  always_comb begin
    c.v <= c.v + a;
    h1++;
  end
  always_comb begin
    d.v <= c.v;
    h2++;
  end
  always_comb begin
    m.n.v <= m.n.v + 1;
    y = f.v;
    h3++;
  end
  always_comb begin
    f.q <= {f.q, a};
    h4++;
  end
  initial begin
    #1 a = 2;
    #1 f.v = 9;
    #1 c = f;
    #1 $display("%0d %0d %0d %0d %p", c.v, d.v, y, m.n.v, f.q);
    $display("ran %0d %0d %0d %0d", h1, h2, h3, h4);
  end
endmodule

// CHECK: 9 0 0 1 '{0, 2}
// CHECK-NEXT: ran 2 1 1 2
