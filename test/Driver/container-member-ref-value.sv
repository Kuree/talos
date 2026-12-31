// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A ref to a member compares the value stored in the element (9.4.2, 13.5.2).
module top;
  class C; endclass
  typedef struct { int k; string s; C h; } Row;
  C h = new;
  Row q[$], d[], a[int];
  int nq, nd, na;
  always @* if (q.size()) nq++;
  always @* if (d.size()) nd++;
  always @* if (a.num()) na++;
  task automatic put(ref string s, ref C c, input int i);
    s = $sformatf("long message %0d", i);
    c = h;
  endtask
  initial begin
    q = '{'{3, "long message 1", h}};
    d = q;
    a[0] = q[0];
    #1 nq = 0; nd = 0; na = 0;
    for (int j = 1; j <= 3; j++) begin
      put(q[0].s, q[0].h, j == 1 ? 1 : 2);
      put(d[0].s, d[0].h, j == 1 ? 1 : 2);
      put(a[0].s, a[0].h, j == 1 ? 1 : 2);
      #1 $display("%0d %0d %0d", nq, nd, na);
    end
  end
endmodule
// CHECK: 0 0 0
// CHECK-NEXT: 1 1 1
// CHECK-NEXT: 1 1 1
