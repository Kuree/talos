// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// 18.4 requires random bits throughout each integral queue and dynamic array
// element (lrm-2023.txt:34395–34405).
module top;
  class C;
    rand bit [99:0] q[$] = '{0};
    rand bit [199:0] a[] = new[1];
  endclass

  C c = new;
  bit q_nonzero, q_distinct, a_nonzero, a_distinct;
  initial begin
    c.srandom(17);
    repeat (8) begin
      if (!c.randomize() || c.q.size() != 1 || c.a.size() != 1)
        $fatal(1, "unconstrained containers changed size or failed to solve");
      q_nonzero |= c.q[0][99:64] != 0;
      q_distinct |= c.q[0][99:64] != c.q[0][35:0];
      a_nonzero |= c.a[0][199:192] != 0;
      a_distinct |= c.a[0][199:192] != c.a[0][7:0];
    end
    $display("queue upper nonzero=%0b distinct=%0b", q_nonzero, q_distinct);
    $display("array upper nonzero=%0b distinct=%0b", a_nonzero, a_distinct);
    $finish;
  end
endmodule

// CHECK: queue upper nonzero=1 distinct=1
// CHECK-NEXT: array upper nonzero=1 distinct=1
