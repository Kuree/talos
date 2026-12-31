// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t.bc | FileCheck %s

// IEEE 1800-2023 7.2.2, 7.4.5 Table 7-1, 7.5.1, 7.8.7, 7.10.1.
// Each element owns its mutable members. Missing entries use the declared
// defaults without restoring a deleted entry or creating a new one.
class node;
endclass
typedef struct {
  int q[$] = '{1, 2};
  int d[] = '{3, 4};
  int a[string] = '{"k":5, default:6};
  node n = null;
  int x = 7;
} row_t;
typedef struct { row_t rows[2]; } box_t;
class holder;
  box_t box;
endclass

module top;
  row_t q[$], fixed[2], dyn[], aa[int];
  function automatic void show(row_t r);
    $display("%0d %0d %0d %0d %0b %0d",
             r.q[0], r.d[1], r.a["k"], r.a["?"], r.n == null, r.x);
  endfunction
  initial begin
    automatic holder h = new;
    q.push_back('{'{8}, '{8, 8}, '{default:8}, null, 8});
    #2 q.delete();
    #1 show(q[0]);
    show(h.box.rows[1]);
    fixed[0].q[0] = 9;
    fixed[0].a["k"] = 10;
    show(fixed[1]);
    dyn = new[1];
    dyn[0].d[1] = 11;
    dyn = new[2](dyn);
    show(dyn[0]);
    show(dyn[1]);
    aa[2].x = 12;
    show(aa[2]);
    show(aa[3]);
    $display("sizes %0d %0d", q.size(), aa.num());
  end
endmodule

// CHECK:      1 4 5 6 1 7
// CHECK-NEXT: 1 4 5 6 1 7
// CHECK-NEXT: 1 4 5 6 1 7
// CHECK-NEXT: 1 11 5 6 1 7
// CHECK-NEXT: 1 4 5 6 1 7
// CHECK-NEXT: 1 4 5 6 1 12
// CHECK-NEXT: 1 4 5 6 1 7
// CHECK-NEXT: sizes 0 1
