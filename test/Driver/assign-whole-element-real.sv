// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 6.12, 9.4.2, 11.4.5: a NaN equals no number, so assigning it
// again to a real inside of a struct or array element is a change, also when
// the whole element or the whole container is assigned, or when a ref argument
// (13.5.2) names the storage. A finite number assigned again, or another part
// of the element, is none.
module top;
  typedef struct { string s; real r[2]; int k; } rec_t;
  typedef struct { int k; rec_t in[$]; } outer_t;
  real x = $bitstoreal(64'h7ff8000000000000);
  rec_t q[$], p[$];
  rec_t a[string];
  rec_t d[];
  outer_t o[$];
  rec_t v;
  real f[4];
  int nq, na, nd, no, nv, nf, nref, idx = 1;

  always @(q[0].r[1]) nq++;
  always @(a["x"].r[1]) na++;
  always @(d[0].r[1]) nd++;
  always @(o[0].in[0].r[1]) no++;
  always @(v.r[1]) nv++;
  always @(f[1]) nf++;

  function automatic rec_t make(real r);
    return '{"text", '{1.0, r}, 3};
  endfunction
  task automatic whole(ref rec_t t); t = t; endtask
  task automatic part(ref rec_t t, input real r); t.r[1] = r; endtask
  task automatic other(ref rec_t t); t.k = 3; t.r[0] = 1.0; endtask
  task automatic any(ref rec_t t, input real r); t.r[idx] = r; endtask
  task automatic number(ref real t, input real r); t = r; endtask
  task automatic watch(ref rec_t t); forever @(t.r[1]) nref++; endtask

  task show(string what);
    #1 $display("%s: q %0d a %0d d %0d o %0d v %0d f %0d ref %0d", what, nq,
                na, nd, no, nv, nf, nref);
    nq = 0; na = 0; nd = 0; no = 0; nv = 0; nf = 0; nref = 0;
  endtask

  task all(real r);
    q = '{make(r)}; a = '{"x": make(r)}; d = '{make(r)};
    o = '{'{1, '{make(r)}}}; v = make(r); f = '{0.0, r, 0.0, 0.0};
  endtask

  initial begin
    all(1.0);
    show("start");
    all(1.0); show("same number");
    all(x); show("new");
    all(x); show("same");
    p = q; q = p; d = d; o = o; show("copy");
    q[0] = make(x); a["x"] = make(x); d[0] = make(x);
    o[0].in[0] = make(x); show("element");
    q[0].k = 3; a["x"].s = "text"; d[0].r[0] = 1.0; o[0].k = 1;
    o[0].in[0].k = 3; v.k = 3; f[0] = 0.0; show("other");
    fork watch(q[0]); join_none
    show("watch");
    whole(q[0]); whole(a["x"]); whole(d[0]); whole(o[0].in[0]); whole(v);
    show("ref whole");
    part(q[0], x); part(a["x"], x); part(d[0], x); part(o[0].in[0], x);
    part(v, x); number(f[1], x); show("ref part");
    other(q[0]); other(a["x"]); other(d[0]); other(o[0].in[0]); other(v);
    number(f[0], 0.0); show("ref other");
    any(q[0], x); any(a["x"], x); any(d[0], x); any(o[0].in[0], x);
    any(v, x); show("ref index");
    idx = 7;
    any(q[0], x); any(a["x"], x); any(d[0], x); any(o[0].in[0], x);
    any(v, x); show("ref no index");
    $finish;
  end
endmodule

// CHECK: same number: q 0 a 0 d 0 o 0 v 0 f 0 ref 0
// CHECK-NEXT: new: q 1 a 1 d 1 o 1 v 1 f 1 ref 0
// CHECK-NEXT: same: q 1 a 1 d 1 o 1 v 1 f 1 ref 0
// CHECK-NEXT: copy: q 1 a 0 d 1 o 1 v 0 f 0 ref 0
// CHECK-NEXT: element: q 1 a 1 d 1 o 1 v 0 f 0 ref 0
// CHECK-NEXT: other: q 0 a 0 d 0 o 0 v 0 f 0 ref 0
// CHECK-NEXT: watch: q 0 a 0 d 0 o 0 v 0 f 0 ref 0
// CHECK-NEXT: ref whole: q 1 a 1 d 1 o 1 v 1 f 0 ref 1
// CHECK-NEXT: ref part: q 1 a 1 d 1 o 1 v 1 f 1 ref 1
// CHECK-NEXT: ref other: q 0 a 0 d 0 o 0 v 0 f 0 ref 0
// CHECK-NEXT: ref index: q 1 a 1 d 1 o 1 v 1 f 0 ref 1
// CHECK-NEXT: ref no index: q 0 a 0 d 0 o 0 v 0 f 0 ref 0
