// RUN: talos -emit-sim %s -o - | FileCheck %s

// Passing a virtual member by ref retains only the virtual variable.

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

// Each process passes the selected member and waits for w.
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.virtual_interface.scope
// CHECK: simulation.suspend.change %arg1 to
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.virtual_interface.scope
// CHECK: simulation.suspend.change %arg1 to
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.virtual_interface.scope
// CHECK: simulation.suspend.change %arg1 to
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.virtual_interface.scope
// CHECK: simulation.suspend.change %arg1 to
// CHECK-LABEL: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.virtual_interface.scope
// CHECK: simulation.suspend.change %arg1 to
