// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 6.12, 9.4.2, 11.4.5: a NaN written to a real member of a
// container element, by itself or with the element or a part of it, wakes
// readers even if the same NaN was there. Writing a non-real sibling (including a nested queue) or an ignored out-of-range
// element does not wake.
module top;
  typedef real rq_t[$];
  typedef struct { real r; int k; } rec_t;
  typedef struct { rec_t part[2]; int n; } deep_t;
  typedef struct { real v; rq_t a; int k; } nest_t;
  typedef struct { rq_t v; rq_t a; int k; } twoq_t;
  typedef union tagged { int i; real r; } tag_t;
  rec_t q[$] = '{'{0.0, 3}};
  rec_t a[string] = '{"x": '{0.0, 3}};
  deep_t d[] = new[1];
  tag_t t[$] = '{tagged i 1};
  nest_t n[$] = '{'{0.0, '{1.0}, 3}};
  twoq_t m[$] = '{'{'{0.0}, '{1.0}, 3}};
  rq_t o[$] = '{'{1.0, 2.0}};
  real x = $bitstoreal(64'h7ff8000000000001);
  int real_q, star_q, real_a, star_a, real_d, star_d, star_t, star_n, star_m,
      star_o, sum, idx = 3;

  always @(q[0].r) real_q++;
  always @* begin sum = q[0].k; star_q++; end
  always @(a["x"].r) real_a++;
  always @* begin sum = a["x"].k; star_a++; end
  always @(d[0].part[1].r) real_d++;
  always @* begin sum = d[0].part[1].k; star_d++; end
  always @* begin if (t[0] matches tagged r .v) sum = 1; star_t++; end
  always @* begin sum = n[0].k; star_n++; end
  always @* begin sum = m[0].k; star_m++; end
  always @* begin sum = $rtoi(o[0][0]); star_o++; end

  task show(string what);
    #1 $display("%s: q %0d %0d a %0d %0d d %0d %0d t %0d n %0d m %0d o %0d",
                what, real_q, star_q, real_a, star_a, real_d, star_d, star_t,
                star_n, star_m, star_o);
    real_q = 0; star_q = 0; real_a = 0; star_a = 0;
    real_d = 0; star_d = 0; star_t = 0; star_n = 0; star_m = 0; star_o = 0;
  endtask

  initial begin
    show("start");
    q[0].r = x; show("q new");
    q[0].r = x; show("q same");
    q[0] = q[0]; show("q whole");
    q[0].k = 3; show("q other");
    q[0].r = 1.0; show("q number");
    q[0].r = 1.0; show("q same number");
    a["x"].r = x; show("a new");
    a["x"].r = x; show("a same");
    a["x"] = a["x"]; show("a whole");
    a["x"].k = 3; show("a other");
    d[0].part[1].r = x; show("d new");
    d[0].part[1].r = x; show("d same");
    d[0].part[idx].r = x; show("d oob");
    d[0].part[1] = d[0].part[1]; show("d part");
    d[0].part[0] = d[0].part[0]; show("d other");
    d[0] = d[0]; show("d whole");
    t[0] = tagged r x; show("t new");
    t[0].r = x; show("t same");
    t[0] = tagged i 1; show("t integer");
    t[0].i = 1; show("t same integer");
    n[0].v = x; show("n new");
    n[0].a = n[0].a; show("n sibling self");
    n[0].a = '{1.0}; show("n sibling equal");
    n[0].v = x; show("n same");
    m[0].v[0] = x; show("m new");
    m[0].a = m[0].a; show("m sibling self");
    m[0].a = '{1.0}; show("m sibling equal");
    m[0].a[0] = 2.0; show("m sibling change");
    o[0][idx] = x; show("o oob");
    $finish;
  end
endmodule

// CHECK: q new: q 1 1 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: q same: q 1 1 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: q whole: q 1 1 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: q other: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: q number: q 1 1 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: q same number: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: a new: q 0 0 a 1 1 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: a same: q 0 0 a 1 1 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: a whole: q 0 0 a 1 1 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: a other: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: d new: q 0 0 a 0 0 d 1 1 t 0 n 0 m 0 o 0
// CHECK-NEXT: d same: q 0 0 a 0 0 d 1 1 t 0 n 0 m 0 o 0
// CHECK-NEXT: d oob: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: d part: q 0 0 a 0 0 d 1 1 t 0 n 0 m 0 o 0
// CHECK-NEXT: d other: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: d whole: q 0 0 a 0 0 d 1 1 t 0 n 0 m 0 o 0
// CHECK-NEXT: t new: q 0 0 a 0 0 d 0 0 t 1 n 0 m 0 o 0
// CHECK-NEXT: t same: q 0 0 a 0 0 d 0 0 t 1 n 0 m 0 o 0
// CHECK-NEXT: t integer: q 0 0 a 0 0 d 0 0 t 1 n 0 m 0 o 0
// CHECK-NEXT: t same integer: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: n new: q 0 0 a 0 0 d 0 0 t 0 n 1 m 0 o 0
// CHECK-NEXT: n sibling self: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: n sibling equal: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: n same: q 0 0 a 0 0 d 0 0 t 0 n 1 m 0 o 0
// CHECK-NEXT: m new: q 0 0 a 0 0 d 0 0 t 0 n 0 m 1 o 0
// CHECK-NEXT: m sibling self: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: m sibling equal: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
// CHECK-NEXT: m sibling change: q 0 0 a 0 0 d 0 0 t 0 n 0 m 1 o 0
// CHECK-NEXT: o oob: q 0 0 a 0 0 d 0 0 t 0 n 0 m 0 o 0
