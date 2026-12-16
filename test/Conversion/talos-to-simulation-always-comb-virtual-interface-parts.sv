// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: always_comb is sensitive to what it reads except
// what it writes, compared by longest static prefix (11.5.3). A member
// through a virtual interface handle is the member of whichever instance the
// handle selects (25.9), so a constant select of it names that part of each:
// writing v.w[1] leaves the read of v.w[0] watched, and writing v.m[1] leaves
// v.m[0] watched. Each block waits on the bits it reads that it does not
// write, besides the handle.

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
// CHECK: %[[BIT0:[0-9]+]] = simulation.ref.extract %{{[0-9]+}} from 0 : !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>> -> !simulation.ref<!simulation.logic<1>>
// CHECK-NEXT: simulation.suspend.any %[[HANDLE]], %[[BIT0]], %{{[0-9]+}} edges [0, 0] to

// CHECK: simulation.func private @{{[a-z_0-9]+}}(%[[CTX2:[^:]+]]: !simulation.context {{.*}}, %[[HANDLE2:[^:]+]]: !simulation.ref<!simulation.virtual_interface<
// CHECK: simulation.context.storage %[[CTX2]][{{[0-9]+}}] : !simulation.ref<!simulation.unpacked_array<
// CHECK: %[[ELEMENT0:[0-9]+]] = simulation.ref.subelement %{{[0-9]+}}{{\[\[}}0{{\]\]}} : {{.*}} -> !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK-NEXT: simulation.suspend.any %[[HANDLE2]], %[[ELEMENT0]], %{{[0-9]+}} edges [0, 0] to
