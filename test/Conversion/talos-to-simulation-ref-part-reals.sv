// RUN: talos -emit-sim %s -o - | FileCheck %s

// Stores through ref arguments need no record of the real fields.
typedef union { int i; real r; } un_t;
typedef struct { string s; real r; real a[2]; un_t u; } rec_t;

module top;
  rec_t v;
  int idx = 1;
  function automatic void member(ref rec_t t, input real x); t.r = x; endfunction
  function automatic void other(ref rec_t t); t.u.i = 3; endfunction
  function automatic void element(ref rec_t t, input real x);
    t.a[idx] = x;
  endfunction
  function automatic void whole(ref rec_t t); t = t; endfunction
  always @(v.r or v.a[1] or v.s or v.u.r) ;
  initial begin
    member(v, 1.0);
    other(v);
    element(v, 1.0);
    whole(v);
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.argument_ref.store {{.*}} : f64, !simulation.argument_ref<f64>
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.argument_ref.store %{{[^ ]+}} to %{{[^ ]+}} : !simulation.unpacked_union
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.argument_ref.store
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-NOT: part =
// CHECK: simulation.argument_ref.store %{{.*}} to %arg1 :
// CHECK-LABEL: simulation.func private @unit_6(
