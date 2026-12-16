// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2: an event expression may select within a class
// property, which is object storage reached through a handle (8.4). The
// select has no handle a wait can watch directly, so an observer evaluates it,
// watching the property and the handle that reaches it, and reports its
// changes and edges, also where a method names the property without this.

typedef struct packed {
  logic v;
  logic [2:0] d;
} r_t;

class C;
  r_t r;
  logic [3:0] w;
  // A method names the property without this.
  task t();
    @(r.v iff w[0]);
  endtask
endclass

module top;
  C c = new;
  initial @(c.r.v);
  initial @(posedge c.w[2]);
  initial c.t();
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %arg1: !simulation.class_handle<@[[T:[^>]+]]>
// CHECK: %[[R:.*]] = simulation.observer.bind @{{observer_[0-9_]+}} values(%arg1, %{{.*}} : !simulation.class_handle<@[[T]]>, !simulation.managed_watch) captures 1
// CHECK: simulation.suspend.observe %[[R]], %{{.*}}, %{{.*}} conditions 1 edges [0]
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[V:.*]] = simulation.observer.bind @{{observer_[0-9_]+}} values(%arg1, %arg1, %{{.*}} : !simulation.ref<!simulation.class_handle<@[[C:[^>]+]]>>, !simulation.ref<!simulation.class_handle<@[[C]]>>, !simulation.managed_watch) captures 1
// CHECK: simulation.suspend.observe %[[V]], %{{.*}}, %arg1 conditions 0 edges [0]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[W:.*]] = simulation.observer.bind @{{observer_[0-9_]+}} values(%arg1, %arg1, %{{.*}} : {{.*}}, !simulation.managed_watch) captures 1
// CHECK: simulation.suspend.observe %[[W]], %{{.*}}, %arg1 conditions 0 edges [1]
