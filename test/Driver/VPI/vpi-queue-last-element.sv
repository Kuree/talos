// $ in the index of a queue is syntax without a value of its own. A design that
// reads or writes such an element compiles with the VPI also where the select
// is the whole expression (IEEE 1800-2023 7.10.1).
// RUN: talos -O3 --vpi=full %s -o %t.exe
// RUN: %t.exe | FileCheck %s

module top;
  int q[$], r[$], m[$][$], v, w[6], c;
  always_comb c = q[$];
  initial begin
    q = '{1, 2, 3};
    m = '{'{4}, '{5, 6}};
    #1 v = q[$];
    w[0] = q[$-1];
    w[1] = m[$][$];
    w[2] = m[0][$];
    r = q[1:$];
    q[$+1] = 9;
    q[$] = 10;
    w[3] = q[$] + 1;
    // CHECK: 3 '{2, 6, 4, 11, 0, 0} '{2, 3} '{1, 2, 3, 10} 10
    #1 $display("%0d %p %p %p %0d", v, w, r, q, c);
  end
endmodule
