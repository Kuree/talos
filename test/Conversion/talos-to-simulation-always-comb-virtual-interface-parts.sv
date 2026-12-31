// RUN: talos -emit-sim %s -o - | FileCheck %s

// Both selects read the virtual variable. Neither adds an instance signal.

interface I;
  logic [3:0] w;
  logic [3:0] m[2];
endinterface

module sub(I i);
  virtual I v;
  initial v = i;
  always_comb
    if (v != null)
      v.w[1] = !v.w[0];
  always_comb
    if (v != null)
      v.m[1] = ~v.m[0];
endmodule

module top;
  I i();
  sub s(i);
endmodule

// CHECK: simulation.func private @{{[a-z_0-9]+}}(%[[CTX:[^:]+]]: !simulation.context {{.*}}, %[[HANDLE:[^:]+]]: !simulation.ref<!simulation.virtual_interface<
// CHECK: simulation.context.storage %[[CTX]][{{[0-9]+}}] : !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK: simulation.suspend.change %[[HANDLE]] to

// CHECK: simulation.func private @{{[a-z_0-9]+}}(%[[CTX2:[^:]+]]: !simulation.context {{.*}}, %[[HANDLE2:[^:]+]]: !simulation.ref<!simulation.virtual_interface<
// CHECK: simulation.context.storage %[[CTX2]][{{[0-9]+}}] : !simulation.ref<!simulation.unpacked_array<
// CHECK: simulation.suspend.change %[[HANDLE2]] to
