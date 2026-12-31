// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t 2>&1 | FileCheck %s
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t.bc 2>&1 | FileCheck %s

// IEEE 1800-2023 7.8.7, 7.9.11, 13.5.2: allocating a nonexistent associative
// array entry via pass-by-reference or member write initializes declared
// container member defaults, while an explicit associative default stays
// independent across allocated entries.

typedef struct {
  int q[$] = '{14, 29};
  int d[] = '{7, 11};
  int a[string] = '{"x": 4, default: 6};
  int k = 3;
} row_t;

module top;
  row_t m[int];
  row_t with_def[int];

  task automatic bump(ref row_t r);
    r.q[0] += 6;
  endtask

  task automatic bump_int(ref int v);
    v += 5;
  endtask

  initial begin
    row_t seed;
    seed.q = '{100, 200};
    seed.d = '{30, 40};
    seed.a = '{"x": 8, default: 9};
    seed.k = 5;
    with_def = '{default: seed};

    bump(m[15]);
    m[20].k = 9;
    bump_int(m[25].q[1]);
    bump_int(m[26].a["x"]);
    bump(with_def[1]);
    bump(with_def[2]);
    #1;
    $display("ref %0d %0d %0d %0d %0d",
             m.num(), m[15].q[0], m[15].a["x"], m[15].d[1], m[15].k);
    $display("member %0d %0d %0d %0d",
             m[20].q[0], m[20].d[1], m[20].a["?"], m[20].k);
    $display("nested %0d %0d %0d %0d",
             m[25].q[0], m[25].q[1], m[26].a["x"], m[26].a["?"]);
    $display("def %0d %0d %0d %0d",
             with_def[1].q[0], with_def[2].q[0], with_def[3].q[0], with_def[1].d[1]);
  end
endmodule

// CHECK-NOT:  warning:
// CHECK:      ref 4 20 4 11 3
// CHECK-NEXT: member 14 11 6 9
// CHECK-NEXT: nested 14 34 9 6
// CHECK-NEXT: def 106 106 100 40
// CHECK-NOT:  warning:
