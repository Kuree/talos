// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 8.11: `this` in a non-static method is the handle of the
// object the method was invoked on. An observer evaluating a wait or event
// expression in such a method binds it once, as a value, also where the
// expression names it, and watches the member it reads (9.4.2, 9.4.3).

class B;
  int n;
  bit done;
  task r();
    @(this.n);
  endtask
  task w();
    wait (this.done);
  endtask
endclass

module top;
  B b = new;
  initial begin
    b.r();
    b.w();
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[R:.*]] = simulation.observer.bind @[[ROBS:observer_[0-9_]+]] values(%arg1, %{{.*}} : !simulation.class_handle<@[[B:.*]]>, !simulation.managed_watch) captures 1
// CHECK: simulation.suspend.observe %[[R]],
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[W:.*]] = simulation.observer.bind @[[WOBS:observer_[0-9_]+]] values(%arg1, %{{.*}} : !simulation.class_handle<@[[B]]>, !simulation.managed_watch) captures 1
// CHECK: simulation.suspend.observe %[[W]],
// CHECK: simulation.func private @[[ROBS]](%arg0: !simulation.context {{{[^}]*}}}, %arg1: !simulation.class_handle<@[[B]]> {{{[^}]*}}}) -> i32
// CHECK: simulation.func private @[[WOBS]](%arg0: !simulation.context {{{[^}]*}}}, %arg1: !simulation.class_handle<@[[B]]> {{{[^}]*}}}) -> i1
