// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 13.5.2: a ref formal of a method names its actual through an
// argument reference, which no direct wait can watch. An event control or a
// wait naming it is evaluated by an observer, which captures the argument
// reference and depends on it (9.4.2, 9.4.3).

class K;
  task f(ref logic s);
    @(posedge s);
  endtask
  task g(ref logic s);
    wait (s);
  endtask
  task h(ref int s);
    wait (s == 2);
  endtask
endclass

module top;
  logic a;
  int i;
  initial begin
    automatic K k = new;
    k.f(a);
    k.g(a);
    k.h(i);
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %arg1: !simulation.class_handle<@[[K:[^>]+]]>
// CHECK-SAME: %arg2: !simulation.argument_ref<!simulation.logic<1>>
// CHECK: %[[F:.*]] = simulation.observer.bind @[[FOBS:observer_[0-9_]+]] values(%arg2, %arg1, %arg2 : !simulation.argument_ref<!simulation.logic<1>>, !simulation.class_handle<@[[K]]>, !simulation.argument_ref<!simulation.logic<1>>) captures 2
// CHECK: simulation.suspend.observe %[[F]], %{{.*}} conditions 0 edges [1]
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[G:.*]] = simulation.observer.bind @{{observer_[0-9_]+}} values(%arg2, %arg1, %arg2 : !simulation.argument_ref<!simulation.logic<1>>, !simulation.class_handle<@[[K]]>, !simulation.argument_ref<!simulation.logic<1>>) captures 2 : !simulation.observer<i1>
// CHECK: simulation.suspend.observe %[[G]],
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[H:.*]] = simulation.observer.bind @{{observer_[0-9_]+}} values(%arg2, %arg1, %arg2 : !simulation.argument_ref<i32>, !simulation.class_handle<@[[K]]>, !simulation.argument_ref<i32>) captures 2 : !simulation.observer<i1>
// CHECK: simulation.suspend.observe %[[H]],
// CHECK: simulation.func private @[[FOBS]](%arg0: !simulation.context {{{[^}]*}}}, %arg1: !simulation.argument_ref<!simulation.logic<1>> {{{[^}]*}}}, %arg2: !simulation.class_handle<@[[K]]> {{{[^}]*}}}) -> !simulation.logic<1>
