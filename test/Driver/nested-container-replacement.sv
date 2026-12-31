// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.wake
// RUN: %t.wake | FileCheck %s

// IEEE 1800-2023 7.6, 7.8.7, 7.10.3, 9.4.2, 13.5.2: assigning a whole
// container or aggregate outdates element references even when values are
// equal (without spurious @* wakeups on unchanged values), sibling writes and
// push/pop keep references alive, and direct writes into missing associative
// entries with struct-member container defaults allocate the entries.

module top;
  typedef int Q[$];
  typedef struct { Q a[2]; } Pair;
  typedef struct { int q[$]; int n; } Row;
  typedef struct { int q[$] = '{4, 8}; int v = 3; } DefRow;
  typedef struct { int n; int q[$]; } Inner;
  typedef struct { Inner a[] = '{'{11, '{21}}, '{12, '{22}}}; } Outer;

  Pair da[];
  Pair aa[string];
  Q replace[2];
  Row rd[];
  Row rm[int];
  int da_wakes, aa_wakes, q_wakes;
  Q outer_q[$], copy_q[$];
  DefRow def_m[int];
  Outer deep_m[int];

  always @* begin
    if (da.size() && da[0].a[0].size())
      da_wakes++;
  end
  always @* begin
    if (aa.exists("a") && aa["a"].a[0].size())
      aa_wakes++;
  end
  always @* begin
    if (outer_q.size() && outer_q[0].size())
      q_wakes++;
  end

  task automatic replace_da(ref int x);
    #1 da[0].a = replace;
    #1 x += 4;
    $display("da_ref=%0d da_elem=%0d da_sz1=%0d da_wakes=%0d",
             x, da[0].a[0][0], da[0].a[1].size(), da_wakes);
  endtask

  task automatic replace_aa(ref int x);
    #1 aa["a"].a = replace;
    #1 x += 4;
    $display("aa_ref=%0d aa_elem=%0d aa_sz1=%0d aa_num=%0d aa_wakes=%0d",
             x, aa["a"].a[0][0], aa["a"].a[1].size(), aa.num(), aa_wakes);
  endtask

  task automatic replace_queue(ref int x);
    rd[0].q = '{7, 8};
    x += 10;
    $display("q_ref=%0d q_elem=%0d", x, rd[0].q[0]);
  endtask

  task automatic keep_siblings(ref int x);
    rm[3].n = 1;
    rm[3].q.push_front(2);
    x += 10;
    $display("sib_ref=%0d sib_q0=%0d sib_q1=%0d sib_n=%0d",
             x, rm[3].q[0], rm[3].q[1], rm[3].n);
  endtask

  task automatic replace_outer(ref int x);
    outer_q = copy_q;
    x += 5;
    $display("outer_ref=%0d outer_elem=%0d", x, outer_q[0][0]);
  endtask

  initial begin
    #1 da = new[1]; da[0].a[0] = '{7};
    replace[0] = '{7}; replace[1] = '{};
    #1 replace_da(da[0].a[0][0]);

    #1 aa["a"].a[0] = '{7};
    #1 replace_aa(aa["a"].a[0][0]);

    rd = new[1]; rd[0].q = '{7, 8};
    replace_queue(rd[0].q[0]);

    rm[3].q = '{7, 8};
    keep_siblings(rm[3].q[0]);

    #1 copy_q = '{'{4, 7}};
    #1 outer_q = copy_q;
    #1 outer_q = copy_q;
    #1 $display("outer_wakes=%0d", q_wakes);
    replace_outer(outer_q[0][0]);

    def_m[2].q[$] = 9;
    def_m[3].q.push_back(5);
    deep_m[0].a[1].q[0] = 123;
    $display("def=%0d %0d %0d %0d deep=%0d %0d %0d",
             def_m[2].q[0], def_m[2].q[1], def_m[3].q[2], def_m.num(),
             deep_m[0].a[0].n, deep_m[0].a[1].q[0], deep_m.num());
  end
endmodule

// CHECK: da_ref=11 da_elem=7 da_sz1=0 da_wakes=1
// CHECK: aa_ref=11 aa_elem=7 aa_sz1=0 aa_num=1 aa_wakes=1
// CHECK: q_ref=17 q_elem=7
// CHECK: sib_ref=17 sib_q0=2 sib_q1=17 sib_n=1
// CHECK: outer_wakes=1
// CHECK: outer_ref=9 outer_elem=4
// CHECK: def=4 9 5 2 deep=11 123 1
