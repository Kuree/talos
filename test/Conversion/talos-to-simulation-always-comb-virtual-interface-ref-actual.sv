// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: always_comb is sensitive to what the functions it
// calls read, except what it or they write. A virtual interface member passed
// by ref or const ref is read by the callee and is no write of the process,
// so the process waits on the member the handle selects, as it does for a
// variable passed by ref.

typedef struct { int x; int z; } st;
interface I; int v; int u; int a[2]; st s; endinterface
class C; function int m(const ref int r); return r + 1; endfunction endclass

module top;
  I i();
  virtual I w = i;
  C c = new;
  int y0, y1, y2, y3, y4;
  function automatic int cf(const ref int r); return r + 1; endfunction
  function automatic int rf(ref int r); return r + 1; endfunction
  always_comb y0 = cf(w.v);
  always_comb y1 = rf(w.u);
  always_comb y2 = cf(w.a[1]);
  always_comb y3 = cf(w.s.x);
  always_comb y4 = c.m(w.v);
endmodule

// Each process waits on the handle and on the member it passes:
// top.i.v is storage 0, top.i.u 1, top.i.a 2 and top.i.s 3.
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.context.storage %arg0[0] : !simulation.ref<i32>
// CHECK: simulation.suspend.any %arg1, %{{[0-9]+}}, {{.*}} edges [0, 0] to
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.context.storage %arg0[1] : !simulation.ref<i32>
// CHECK: simulation.suspend.any %arg1, %{{[0-9]+}}, {{.*}} edges [0, 0] to
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.context.storage %arg0[2] : !simulation.ref<!simulation.unpacked_array
// CHECK: simulation.suspend.any %arg1, %{{[0-9]+}}, {{.*}} edges [0, 0] to
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.context.storage %arg0[3] : !simulation.ref<!simulation.unpacked_struct
// CHECK: simulation.suspend.any %arg1, %{{[0-9]+}}, {{.*}} edges [0, 0] to
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.context.storage %arg0[0] : !simulation.ref<i32>
// CHECK: simulation.suspend.any %arg2, %arg1, %{{[0-9]+}}, {{.*}} edges [0, 0, 0] to
