// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// A task stores through a ref argument bound to an element of a queue held
// in a queue, in an associative array, two levels down, or in a struct held
// in a queue. The store changes the inner queue in place, and with it each
// array holding it, so the always_comb blocks reading them wake (IEEE
// 1800-2023 9.2.2.2.1, 9.4.2). Storing the value the element already holds
// wakes none of them, and so does a store after the element holding the
// inner queue was deleted (13.5.2).

module native_container_nested_ref_store;
  typedef struct {
    int q[$];
    int k;
  } s_t;
  int qq[$][$];
  int aq[string][$];
  int q3[$][$][$];
  s_t qs[$];
  int qd[$][$];
  int nq, na, n3, nt, ns, nd, sq, sa, s3, st, ss, sd;
  int seen_q, seen_a, seen_3, seen_t, seen_s, seen_d;

  function automatic int total(int v[$][$]);
    foreach (v[i, j]) total += v[i][j];
  endfunction

  always_comb begin nq++; sq = qq[0].sum(); end
  always_comb begin na++; sa = aq["k"].sum(); end
  always_comb begin n3++; s3 = q3[0][0].sum(); end
  always_comb begin nt++; st = total(qq); end
  always_comb begin ns++; ss = qs[0].q.sum(); end
  always_comb begin nd++; sd = total(qd); end

  task automatic set(ref int v, input int x);
    #1 v = x;
  endtask

  initial begin
    qq = '{'{1, 2}};
    aq["k"] = '{1, 2};
    q3 = '{'{'{1, 2}}};
    qs = '{'{'{1, 2}, 0}};
    #1 seen_q = nq;
    seen_a = na;
    seen_3 = n3;
    seen_t = nt;
    seen_s = ns;
    set(qq[0][1], 2);
    set(aq["k"][1], 2);
    set(q3[0][0][1], 2);
    set(qs[0].q[1], 2);
    #1 $display("same %0d %0d %0d %0d %0d", nq - seen_q, na - seen_a,
                n3 - seen_3, nt - seen_t, ns - seen_s);
    // CHECK: same 0 0 0 0 0
    set(qq[0][1], 5);
    set(aq["k"][1], 6);
    set(q3[0][0][1], 7);
    set(qs[0].q[1], 8);
    #1 $display("new %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d", nq - seen_q,
                na - seen_a, n3 - seen_3, nt - seen_t, ns - seen_s, sq, sa, s3,
                st, ss);
    // CHECK-NEXT: new 1 1 1 1 1 6 7 8 6 9
    set(qq[0][2], 4);
    #1 $display("append %0d %0d %0d %0d", nq - seen_q, nt - seen_t, sq, st);
    // CHECK-NEXT: append 2 2 10 10
    qd = '{'{1, 2}, '{3, 4}};
    #1 seen_d = nd;
    fork
      set(qd[0][1], 9);
    join_none
    // The task binds its ref before the element holding the queue goes.
    #0 qd.delete(0);
    #2 $display("stale %0d %0d", nd - seen_d, sd);
    // CHECK-NEXT: stale 1 7
    $finish;
  end
endmodule
