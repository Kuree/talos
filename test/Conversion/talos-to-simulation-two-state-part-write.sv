// RUN: talos -emit-sim %s -o - | FileCheck %s

// A 2-state value has no place for the X and Z bits around a part of it that is
// written, so the write merges in the 4-state storage of the union (IEEE
// 1800-2023 7.3). A struct without a union needs no merge.
module top;
  typedef union { logic [15:0] word; struct { byte a; byte b; } bytes; } union_t;
  class C;
    union_t u;
    struct { byte a; logic [7:0] b; } plain;
  endclass
  C c = new;
  // CHECK-LABEL: simulation.func private @unit_1(
  // CHECK: %[[OLD:.*]] = simulation.managed.load
  // CHECK: %[[VIEW:.*]] = simulation.union.construct %[[OLD]] as 1
  // CHECK: %[[BITS:.*]] = simulation.union.extract %[[VIEW]][0]
  // CHECK: %[[MERGED:.*]] = simulation.logic.insert %{{.*}} into %[[BITS]]
  // CHECK: %[[NEW:.*]] = simulation.union.construct %[[MERGED]] as 0
  // CHECK: %[[VALUE:.*]] = simulation.union.extract %[[NEW]][1]
  // CHECK: simulation.managed.store %[[VALUE]]
  initial c.u.bytes.b = 5;
  // CHECK-LABEL: simulation.func private @unit_2(
  // CHECK-NOT: simulation.logic.insert
  // CHECK: simulation.managed.store
  initial c.plain.a = 5;
endmodule
