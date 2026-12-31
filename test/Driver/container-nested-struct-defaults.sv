// RUN: talos -O3 %s -o %t && %t > %t.out 2> %t.err && FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc > %t.out 2> %t.err && FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err

// IEEE 1800-2023 7.2.2, 7.4.5 Table 7-1, 7.8.6: an outer struct field
// initializer supplies all nested parts, including container and scalar
// members that have no initializer of their own.
module top;
  typedef struct { int v; int q[$]; } inner_t;
  typedef struct { inner_t i = '{v: 23, q: '{5, 6}}; int k = 7; } outer_t;

  outer_t q[$], live_q[$], d[], m[int], fixed[2], r;
  int oob = 4;

  initial begin
    r = q[3];
    // CHECK: queue 23 6 7 0
    $display("queue %0d %0d %0d %0d", r.i.v, r.i.q[1], r.k, q.size());
    // CHECK-NEXT: dyn 23 7 0
    $display("dyn %0d %0d %0d", d[2].i.v, d[2].k, d.size());
    // CHECK-NEXT: map 5 6 23 0
    // WARN: warning: {{.*}}container-nested-struct-defaults.sv:24:
    // WARN-NEXT: warning: {{.*}}container-nested-struct-defaults.sv:24:
    // WARN-NEXT: warning: {{.*}}container-nested-struct-defaults.sv:24:
    $display("map %0d %0d %0d %0d", m[1].i.q[0], m[2].i.q[1], m[3].i.v, m.num());
    // CHECK-NEXT: fixed 23 5 6
    $display("fixed %0d %0d %0d", fixed[oob].i.v, fixed[oob].i.q[0], fixed[oob].i.q[1]);
    r.i.v = 71;
    r.i.q = '{33};
    live_q.push_back(r);
    // CHECK-NEXT: live 71 1 33 0
    $display("live %0d %0d %0d %0d",
             live_q[0].i.v, live_q[0].i.q.size(), live_q[0].i.q[0], live_q[0].i.q[1]);
    r.i.v = 88;
    r.i.q = '{};
    live_q.push_back(r);
    // CHECK-NEXT: empty 88 0
    $display("empty %0d %0d", live_q[1].i.v, live_q[1].i.q.size());
  end
endmodule
