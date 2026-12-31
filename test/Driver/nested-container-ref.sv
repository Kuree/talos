// RUN: talos -O0 %s -o %t.o0.native
// RUN: %t.o0.native | FileCheck %s
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.o0.bytecode
// RUN: %t.o0.bytecode | FileCheck %s
// RUN: talos -O3 %s -o %t.o3.native
// RUN: %t.o3.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.o3.bytecode
// RUN: %t.o3.bytecode | FileCheck %s

// IEEE 1800-2023 7.10.3, 13.5.2: mutating an element or applying a queue or
// associative method to a nested container keeps active ref arguments bound
// to surviving elements alive, while real copies remain independent and
// outdated references stay detached.

module nested_container_ref;
  typedef struct {
    int a[$];
    int b[$];
    int x;
  } rec_t;

  class box_t;
    int q[$][$];
    rec_t s;
  endclass

  int q[$][$];
  int da[][$];
  int aa[int][$];
  int aa_def[int][$];
  int qd[$][];
  int qa[$][int];
  int q3[$][$][$];
  rec_t rq[$];
  box_t box;
  int qb[$][$ : 2];
  int proc_seen;

  task automatic watch_and_write(ref int r, input int next_val, output int seen);
    #2 seen = r;
    #1 r = next_val;
  endtask

  task automatic watch_const(const ref int r, output int seen);
    #2 seen = r;
  endtask

  task automatic wait_event_on_ref(ref int r, output int seen);
    @(r) seen = r;
  endtask

  task automatic check_struct_siblings(ref int ra, ref int rb,
                                       output int sa, output int sb);
    rq[0].x = 99;
    rq[0].a[1] = 7;
    rq[0].b[0] = 21;
    sa = ra;
    sb = rb;
  endtask

  task automatic check_methods(ref int r, ref int qm[$][$], output int v1,
                               output int v2, output int v3, output int v4,
                               output int v5, output int v6, output int v7);
    int tmp;
    qm[0].push_back(9);
    qm[0][1] = 11;
    v1 = r;
    qm[0].push_front(1);
    qm[0][2] = 12;
    v2 = r;
    qm[0].insert(0, 0);
    qm[0][3] = 13;
    v3 = r;
    qm[0].delete(0);
    qm[0][2] = 14;
    v4 = r;
    tmp = qm[0].pop_front();
    qm[0][1] = 15;
    v5 = r;
    tmp = qm[0].pop_back();
    qm[0][1] = 16;
    v6 = r;
    qm[0].reverse();
    qm[0][0] = 17;
    v7 = r;
  endtask

  task automatic check_bounded(ref int kept, ref int dropped,
                               output int sk, output int sd);
    qb[0].push_front(99);
    qb[0][2] = 7;
    dropped = 88;
    sk = kept;
    sd = qb[0][2];
  endtask

  task automatic check_compound_and_foreach(ref int r, ref int qm[$][$],
                                            output int s1, output int s2,
                                            output int s3);
    qm[0][1] += 2;
    s1 = r;
    qm[0][1]++;
    s2 = r;
    foreach (qm[i, j])
      if (i == 0 && j == 1)
        qm[i][j] = 30;
    s3 = r;
  endtask

  task automatic check_outdated(ref int r_del, ref int r_assign,
                                ref int r_resize, ref int r_aadel,
                                output int d1, output int d2,
                                output int d3, output int d4);
    q[0].delete(1);
    q[0].push_back(50);
    r_del = 91;
    d1 = q[0][1];

    da[0] = '{10, 20};
    da[0][1] = 60;
    d2 = r_assign;

    qd[0] = new[3](qd[0]);
    qd[0][1] = 70;
    d3 = r_resize;

    qa[0].delete(1);
    qa[0][1] = 80;
    d4 = r_aadel;
  endtask

  task automatic check_assoc_def_ref(ref int r, output int before_w);
    before_w = r;
    r = 77;
  endtask

  initial begin
    int s_q, s_da, s_aa, s_aad, s_qd, s_qa, s_q3, s_box_q, s_box_s;
    int s_const, s_ev, sa, sb, m1, m2, m3, m4, m5, m6, m7, sk, sd;
    int c1, c2, c3, d1, d2, d3, d4, def_seen;
    int q_copy[$][$], q_eq[$][$];
    int aa_logic[logic [3:0]][$];

    // Core nested shapes, const ref, and write-back through ref.
    q = '{'{4, 5}};
    da = new[1];
    da[0] = '{4, 5};
    aa[1] = '{4, 5};
    aa_def = '{default: '{4, 5}};
    aa_def[1] = '{4, 5};
    qd = '{new[2]};
    qd[0][0] = 4;
    qd[0][1] = 5;
    qa = '{'{1: 5}};
    q3 = '{'{'{4, 5}}};
    box = new();
    box.q = '{'{4, 5}};
    box.s = '{a: '{4, 5}, b: '{20}, x: 1};

    fork
      watch_and_write(q[0][1], 40, s_q);
      watch_and_write(da[0][1], 41, s_da);
      watch_and_write(aa[1][1], 42, s_aa);
      watch_and_write(aa_def[1][1], 43, s_aad);
      watch_and_write(qd[0][1], 44, s_qd);
      watch_and_write(qa[0][1], 45, s_qa);
      watch_and_write(q3[0][0][1], 46, s_q3);
      watch_and_write(box.q[0][1], 47, s_box_q);
      watch_and_write(box.s.a[1], 48, s_box_s);
      watch_const(q[0][1], s_const);
      wait_event_on_ref(q[0][1], s_ev);
      begin
        #1;
        q[0][1] = 7;
        da[0][1] = 7;
        aa[1][1] = 7;
        aa_def[1][1] = 7;
        qd[0][1] = 7;
        qa[0][1] = 7;
        q3[0][0][1] = 7;
        box.q[0][1] = 7;
        box.s.a[1] = 7;
      end
    join

    $display("shapes %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d",
             s_q, s_da, s_aa, s_aad, s_qd, s_qa, s_q3, s_box_q, s_box_s,
             s_const, s_ev);
    // CHECK: shapes 7 7 7 7 7 7 7 7 7 7 7
    $display("writeback %0d %0d %0d %0d %0d %0d %0d %0d %0d",
             q[0][1], da[0][1], aa[1][1], aa_def[1][1], qd[0][1], qa[0][1],
             q3[0][0][1], box.q[0][1], box.s.a[1]);
    // CHECK-NEXT: writeback 40 41 42 43 44 45 46 47 48

    // Queue in struct in queue, sibling scalar and sibling queue writes.
    rq = '{'{a: '{4, 5}, b: '{20}, x: 1}};
    check_struct_siblings(rq[0].a[1], rq[0].b[0], sa, sb);
    $display("struct %0d %0d %0d", sa, sb, rq[0].x);
    // CHECK-NEXT: struct 7 21 99

    // Queue mutating methods and bounded queue discard.
    q = '{'{4, 5}};
    check_methods(q[0][1], q, m1, m2, m3, m4, m5, m6, m7);
    $display("methods %0d %0d %0d %0d %0d %0d %0d",
             m1, m2, m3, m4, m5, m6, m7);
    // CHECK-NEXT: methods 11 12 13 14 15 16 17

    qb = '{'{1, 2, 3}};
    check_bounded(qb[0][1], qb[0][2], sk, sd);
    $display("bounded %0d %0d", sk, sd);
    // CHECK-NEXT: bounded 7 7

    // Compound assignment, increment, and foreach.
    q = '{'{4, 5}};
    check_compound_and_foreach(q[0][1], q, c1, c2, c3);
    $display("ops %0d %0d %0d", c1, c2, c3);
    // CHECK-NEXT: ops 7 8 30

    // Real copies stay copies (empty target and already-equal target).
    q = '{'{4, 5}};
    q_copy = q;
    q_eq = '{'{4, 5}};
    q_eq = q;
    q[0][1] = 7;
    $display("copies %0d %0d %0d", q[0][1], q_copy[0][1], q_eq[0][1]);
    // CHECK-NEXT: copies 7 5 5

    // Outdated references stay outdated (7.10.3, 13.5.2, 7.5.1).
    q = '{'{4, 5}};
    da[0] = '{4, 5};
    qd[0] = new[2];
    qd[0][0] = 4;
    qd[0][1] = 5;
    qa[0][1] = 5;
    check_outdated(q[0][1], da[0][1], qd[0][1], qa[0][1], d1, d2, d3, d4);
    $display("outdated %0d %0d %0d %0d", d1, d2, d3, d4);
    // CHECK-NEXT: outdated 50 5 5 5

    // Passing missing or X-key associative default element by ref does not
    // mutate the default value (7.8.6, 7.8.7, 7.9.11).
    aa_def = '{default: '{4, 5}};
    check_assoc_def_ref(aa_def[5][1], def_seen);
    aa_logic = '{default: '{4, 5}};
    check_assoc_def_ref(aa_logic[4'b01x0][1], proc_seen);
    $display("assoc_def %0d %0d %0d %0d %0d %0d",
             def_seen, aa_def.exists(5), aa_def[5][1], aa_def[99][1],
             aa_logic.exists(4'b01x0), aa_logic[4'd9][1]);
    // CHECK-NEXT: assoc_def 5 1 77 5 0 5
    $finish;
  end
endmodule
