// RUN: talos -emit-sim %s -o - | FileCheck %s

// X and Z read as zero through a two-state member (7.2.1, 9.4.2).
// A posedge tests the converted value with an observer. A change wait
// compares the known ones in its range, both at first arm and on rearm.

typedef struct packed {
  bit a;
  bit [1:0] b;
  logic c;
} m_t;

module top;
  m_t d;
  wire m_t n;
  assign n = d;
  int pa, cb;
  always @(posedge d.a) pa++;
  always @(d.b) cb++;
  initial wait (n.a);
endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.logic.to_bits
// CHECK: %[[BIT:.*]] = simulation.ref.extract %arg1 from 3 {{.*}} -> !simulation.ref<!simulation.logic<1>>
// CHECK-NEXT: %[[A:.*]] = simulation.observer.bind @{{observer_[0-9_]+}} values(%arg1, %[[BIT]] :
// CHECK: simulation.suspend.observe %[[A]], %{{.*}} conditions 0 edges [1] {{.*}} : !simulation.observer<i1>, i1
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[B:.*]] = simulation.ref.extract %arg1 from 1 : {{.*}} -> !simulation.ref<!simulation.logic<2>>
// CHECK: simulation.suspend.any %[[B]], %{{.*}} edges [4, 0] to
// CHECK-LABEL: simulation.func private @unit_2.$arm(
// CHECK: %[[INITIAL:.*]] = simulation.ref.extract %arg1 from 1 : {{.*}} -> !simulation.ref<!simulation.logic<2>>
// CHECK: simulation.suspend.any %[[INITIAL]] edges [4] to
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[NA:.*]] = simulation.ref.extract %arg2 from 3 : {{.*}} -> !simulation.ref<!simulation.logic<1>>
// CHECK: %[[VALUE:.*]] = simulation.ref.load %[[NA]] : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
// CHECK: %[[TRUE:.*]] = simulation.logic.to_bits %[[VALUE]] : !simulation.logic<1> -> i1
// CHECK: cf.cond_br %[[TRUE]]
// CHECK: simulation.suspend.change %[[NA]] to {{.*}}schedule.condition_wait
