// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3: a queue read or class property depends on the
// object the variable holds when it is evaluated. The waiting process watches
// the objects its variables hold when it suspends; its observer reports each
// managed value it reads on every evaluation, so the wait follows the variable
// to a new object, such as the queue a first push_back creates.

// The level wait renews the object watch at each test. The subsequent
// event control uses an observer to compare the value on every change.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.any
// CHECK-SAME: schedule.condition_wait
// CHECK: %[[QWATCH:.+]] = simulation.managed.watch container_size
// CHECK: simulation.observer.bind @[[QOBS:observer_[0-9_]+]] values({{.*}}, %[[QWATCH]] :

// h.inner.x watches the member and the handle the chain loads.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[OUTER:.+]] = simulation.class.field_ref %{{.+}}[@__talos_class_{{.+}}_C_field_1]
// CHECK: %[[INNER:.+]] = simulation.class.field_ref %{{.+}}[@__talos_class_{{.+}}_I_field_0]
// CHECK: %[[XWATCH:.+]] = simulation.managed.watch field %[[INNER]]
// CHECK: %[[HWATCH:.+]] = simulation.managed.watch field %[[OUTER]]
// CHECK: simulation.observer.bind @[[IOBS:observer_[0-9_]+]] values({{.*}}, %[[XWATCH]], %[[HWATCH]] :

// A monitor evaluates its arguments itself and reports the size that it reads
// (21.2.3). Its wait has a place for what the evaluation reports.
// CHECK: simulation.observer.reads_begin %[[MCTX:.+]]
// CHECK: %[[MREAD:.+]] = simulation.managed.watch container_size
// CHECK-NEXT: simulation.observer.managed_read %[[MCTX]], %[[MREAD]]
// CHECK: simulation.monitor.changed
// CHECK: %[[MNULL:.+]] = simulation.managed.watch.null
// CHECK: simulation.observer.bind @{{.+}} values(%{{.+}}, %[[MNULL]] :

// Each evaluation reports the queue it reads, once.
// CHECK: simulation.func private @[[QOBS]](%[[QCTX:[^:]+]]:
// CHECK: %[[QREAD:.+]] = simulation.managed.watch container_size
// CHECK-NEXT: simulation.observer.managed_read %[[QCTX]], %[[QREAD]]
// CHECK-NOT: simulation.observer.managed_read
// CHECK: simulation.return

// CHECK: simulation.func private @observer_{{[0-9_]+}}(%[[HCTX:[^:]+]]:
// CHECK: %[[HREAD:.+]] = simulation.managed.watch field
// CHECK-NEXT: simulation.observer.managed_read %[[HCTX]], %[[HREAD]]
// CHECK: simulation.return

// CHECK: simulation.func private @[[IOBS]](%[[ICTX:[^:]+]]:
// CHECK: %[[IHREAD:.+]] = simulation.managed.watch field %{{.+}} : !simulation.managed_ref<!simulation.class_handle
// CHECK-NEXT: simulation.observer.managed_read %[[ICTX]], %[[IHREAD]]
// CHECK: %[[IXREAD:.+]] = simulation.managed.watch field %{{.+}} : !simulation.managed_ref<i32
// CHECK-NEXT: simulation.observer.managed_read %[[ICTX]], %[[IXREAD]]
// CHECK: simulation.return

class I;
  int x;
endclass

class C;
  int x;
  I inner;
endclass

module top;
  int q[$];
  int d[$];
  C h;
  initial begin
    wait (q.size() == 2);
    @(q.size() == 2);
    $display("q");
  end
  initial begin
    @(h.x);
    $display("h");
  end
  // Writing h.inner selects another object's x: the wait watches the handle
  // it loads on the way as well as the member.
  initial begin
    @(h.inner.x);
    $display("inner");
  end
  initial $monitor("%0d", d.size());
endmodule
