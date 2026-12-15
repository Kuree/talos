// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// A task stores through a ref argument bound to an element of a queue, an
// associative array and a dynamic array, which always_comb blocks read whole.
// Storing the value the element already holds is no change (IEEE 1800-2023
// 9.4.2) and wakes no block; a new value wakes its reader once.

module native_container_ref_same_value_store;
  int q[$];
  int a[string];
  int d[];
  int nq, na, nd, sq, sa, sd, seen_q, seen_a, seen_d;

  always_comb begin nq++; sq = q.sum(); end
  always_comb begin na++; sa = a.size() + (a.exists("k") ? a["k"] : 0); end
  always_comb begin nd++; sd = d.sum(); end

  task automatic set(ref int v, input int x);
    #1 v = x;
  endtask

  initial begin
    q = '{7};
    a["k"] = 7;
    d = new[1];
    d[0] = 7;
    #1 seen_q = nq;
    seen_a = na;
    seen_d = nd;
    set(q[0], 7);
    set(a["k"], 7);
    set(d[0], 7);
    #1 $display("same %0d %0d %0d", nq - seen_q, na - seen_a, nd - seen_d);
    // CHECK: same 0 0 0
    set(q[0], 8);
    set(a["k"], 9);
    set(d[0], 10);
    #1 $display("new %0d %0d %0d %0d %0d %0d", nq - seen_q, na - seen_a,
                nd - seen_d, sq, sa, sd);
    // CHECK-NEXT: new 1 1 1 8 10 10
    $finish;
  end
endmodule
