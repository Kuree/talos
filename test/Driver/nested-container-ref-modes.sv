// RUN: talos -O3 --two-state %s -o %t.twostate
// RUN: %t.twostate | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.generic
// RUN: %t.generic | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.wakeups
// RUN: %t.wakeups | FileCheck %s

// IEEE 1800-2023 7.10.3, 9.2.2.2.1, 9.4.2, 13.5.2: in-place nested container
// writes wake watches on enclosing containers without spurious same-value
// wakeups, preserve sibling containers on ref-struct updates, and keep
// associative defaults isolated on slice and nested writes.

module nested_container_ref_modes;
  typedef struct {
    int a[$];
    int b[$];
    int x;
  } rec_t;
  typedef struct {
    rec_t inner;
    int y;
  } outer_t;

  class box_t;
    rec_t s;
  endclass

  int q3[$][$][$];
  rec_t rq[$];
  outer_t oq[$];
  box_t box;
  int h_q3 = 0, h_rq = 0, h_oq = 0, h_box = 0;
  int v_q3, v_rq, v_oq, v_box;

  function automatic int sum3(int m[$][$][$]);
    int t = 0;
    foreach (m[i, j, k]) t += m[i][j][k];
    return t;
  endfunction

  always_comb begin h_q3++; v_q3 = sum3(q3); end
  always_comb begin
    int t;
    t = 0;
    h_rq++;
    foreach (rq[i]) begin
      t += rq[i].x;
      foreach (rq[i].a[j]) t += rq[i].a[j];
      foreach (rq[i].b[j]) t += rq[i].b[j];
    end
    v_rq = t;
  end
  always_comb begin
    int t;
    t = 0;
    h_oq++;
    foreach (oq[i]) begin
      t += oq[i].y + oq[i].inner.x;
      foreach (oq[i].inner.a[j]) t += oq[i].inner.a[j];
      foreach (oq[i].inner.b[j]) t += oq[i].inner.b[j];
    end
    v_oq = t;
  end
  always_comb begin
    h_box++;
    v_box = (box != null) ? box.s.a.sum() : 0;
  end

  task automatic write_sibling(ref rec_t s);
    s.x = 99;
  endtask

  task automatic replace_a(ref rec_t s);
    s.a = '{100, 200};
  endtask

  task automatic check_outer_refs(ref int ea, ref int eb,
                                  output int s1, output int s2,
                                  output int w_stale, output int w_live);
    int b0;
    write_sibling(oq[0].inner);
    oq[0].inner.a[1] = 17;
    s1 = ea;
    replace_a(oq[0].inner);
    #1;
    b0 = h_oq;
    ea = 888;
    #1;
    w_stale = h_oq - b0;
    oq[0].inner.b[0] = 66;
    s2 = eb;
    #1;
    b0 = h_oq;
    oq[0].inner.a[1] = 201;
    #1;
    w_live = h_oq - b0;
  endtask

  task automatic set_out(output int x);
    x = 42;
  endtask

  task automatic bump_inout(inout int x);
    x = x + 10;
  endtask

  task automatic check_slice_concat(ref int e, ref int qs[$][$],
                                    output int s1, output int s2,
                                    output int s3, output int s4);
    qs[0][1:2] = '{80, 90};
    s1 = e;
    bump_inout(qs[0][1]);
    s2 = e;
    set_out(qs[0][1]);
    s3 = e;
    {qs[0][0], qs[0][1]} = {32'd11, 32'd22};
    s4 = e;
  endtask

  task automatic check_row_ref_watch(ref int row[$]);
    row[1] = 33;
  endtask

  initial begin
    int b_q3, b_rq, b_box, same_q3, same_rq, same_box, diff_q3, diff_rq, diff_box;
    int s1, s2, w_stale, w_live, sc1, sc2, sc3, sc4;
    int qs[$][$];
    int aa_def[int][$];
    int aa_str[string][$];
    rec_t aa_in[int];
    rec_t aa_out[int][int];

    q3 = '{'{'{4, 5}}};
    rq = '{'{a: '{4, 5}, b: '{10}, x: 1}};
    oq = '{'{inner: '{a: '{4, 5}, b: '{10}, x: 1}, y: 3}};
    box = new();
    box.s = '{a: '{4, 5}, b: '{10}, x: 1};
    #1;
    b_q3 = h_q3; b_rq = h_rq; b_box = h_box;
    q3[0][0][1] = 5;
    rq[0].a[1] = 5;
    rq[0].x = 1;
    box.s.a[1] = 5;
    #1;
    same_q3 = h_q3 - b_q3;
    same_rq = h_rq - b_rq;
    same_box = h_box - b_box;

    check_row_ref_watch(q3[0][0]);
    rq[0].a[1] = 6;
    box.s.a[1] = 6;
    #1;
    diff_q3 = h_q3 - b_q3;
    diff_rq = h_rq - b_rq;
    diff_box = h_box - b_box;
    $display("watch %0d %0d %0d %0d %0d %0d %0d %0d %0d",
             same_q3, same_rq, same_box, diff_q3, diff_rq, diff_box,
             v_q3, v_rq, v_box);
    // always_comb does not wait for the properties of box (9.2.2.2.1).
    // CHECK: watch 0 0 0 1 1 0 37 21 9

    check_outer_refs(oq[0].inner.a[1], oq[0].inner.b[0],
                     s1, s2, w_stale, w_live);
    $display("outer %0d %0d %0d %0d %0d %0d",
             s1, s2, w_stale, w_live, oq[0].inner.a[1], v_oq);
    // CHECK-NEXT: outer 17 66 0 1 201 469

    qs = '{'{1, 2, 3}};
    check_slice_concat(qs[0][1], qs, sc1, sc2, sc3, sc4);
    $display("slice_concat %0d %0d %0d %0d %0d", sc1, sc2, sc3, sc4, qs[0][0]);
    // CHECK-NEXT: slice_concat 80 90 42 22 11

    aa_def = '{default: '{1, 2, 3, 4}};
    aa_def[5][1:2] = '{80, 90};
    aa_str["k"] = '{1, 2};
    check_row_ref_watch(aa_str["k"]);
    aa_in[2] = '{a: '{5, 6}, b: '{7}, x: 1};
    aa_out = '{default: aa_in};
    aa_out[1][2].x = 99;
    aa_out[1][2].a[1] = 77;
    $display("assoc %0d %0d %0d %0d %0d %0d %0d %0d",
             aa_def.exists(5), aa_def[5][1], aa_def[99][1], aa_str["k"][1],
             aa_out[1][2].x, aa_out[1][2].a[1],
             aa_out[99][2].x, aa_out[99][2].a[1]);
    // CHECK-NEXT: assoc 1 80 2 33 99 77 1 6
    $finish;
  end
endmodule
