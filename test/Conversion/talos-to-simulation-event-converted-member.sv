// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.2.1: a 2-state member of a 4-state packed struct reads as
// the 2-state conversion of its bits, so an edge or change of it is one of
// that value (9.4.2): a member going from 0 to x reads 0 to 0 and has no
// posedge. An observer evaluates the member to detect it. A wait on the member of
// a net tests the converted value itself; the storage that the net copies keeps
// its four-state domain.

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
// CHECK: %[[A:.*]] = simulation.observer.bind @{{observer_[0-9_]+}} values(%arg1, %arg1 :
// CHECK: simulation.suspend.observe %[[A]], %{{.*}} conditions 0 edges [1] {{.*}} : !simulation.observer<i1>, i1
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[B:.*]] = simulation.observer.bind @{{observer_[0-9_]+}} values(%arg1, %arg1 :
// CHECK: simulation.suspend.observe %[[B]], %{{.*}} conditions 0 edges [0] {{.*}} : !simulation.observer<i2>, i2
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[NA:.*]] = simulation.ref.extract %arg2 from 3 : {{.*}} -> !simulation.ref<!simulation.logic<1>>
// CHECK: %[[VALUE:.*]] = simulation.ref.load %[[NA]] : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
// CHECK: %[[TRUE:.*]] = simulation.logic.to_bits %[[VALUE]] : !simulation.logic<1> -> i1
// CHECK: cf.cond_br %[[TRUE]]
// CHECK: simulation.suspend.change %[[NA]] to {{.*}}schedule.condition_wait
