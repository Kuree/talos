// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 10.5, 7.6: a declaration initializer is a procedural
// assignment of each element, so the variable holds its own queues: an
// initializer naming another variable copies it, and the elements of a
// replicated pattern (10.9.1: '{2{y}} is '{y, y}) are copies of one value.
// A pattern built for the initializer alone is stored as it is.

module top;
  int x[$] = '{1};
  int r[2][$] = '{2{'{1}}};
  class C;
    int p[$] = x;
  endclass
  initial begin
    automatic int n[$] = x;
    automatic int l[$] = '{1, 2};
    automatic int a[string] = '{"k": 1, default: 2};
    automatic C c = new;
    n[0] = 2;
    l[0] = 3;
    a["j"] = 3;
    r[1][0] = 4;
    $display("%p %p %p %p %p %p", x, r, c.p, n, l, a);
  end
endmodule

// The replicated pattern stores two copies of its one queue.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[ITEM:.*]] = simulation.container.create
// CHECK: simulation.container.write %[[ITEM]]
// CHECK: %[[COPY0:.*]] = simulation.container.clone %[[ITEM]]
// CHECK: %[[COPY1:.*]] = simulation.container.clone %[[ITEM]]
// CHECK: %[[ARRAY:.*]] = simulation.aggregate.construct %[[COPY0]], %[[COPY1]]
// CHECK: simulation.ref.store %[[ARRAY]]

// The automatic n copies x; the literals of l and a are stored as they are.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[X:.*]] = simulation.ref.load %arg1
// CHECK-NEXT: simulation.container.clone %[[X]]
// CHECK: %[[LITERAL:.*]] = simulation.container.create
// CHECK-NOT: simulation.container.clone %[[LITERAL]]
// CHECK: %[[ASSOC:.*]] = simulation.assoc.create
// CHECK-NOT: simulation.container.clone %[[ASSOC]]
// CHECK: simulation.return

// The property initializer copies x.
// CHECK-LABEL: simulation.func private @__talos_class_s{{[0-9]+}}_C_implicit_new(
// CHECK: %[[XP:.*]] = simulation.ref.load
// CHECK: %[[PROPERTY:.*]] = simulation.container.clone %[[XP]]
// CHECK: simulation.managed.store %[[PROPERTY]] to
