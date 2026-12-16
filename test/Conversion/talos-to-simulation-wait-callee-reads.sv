// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2: changing an object data member, an aggregate element
// or the size of a dynamically sized array that a method called in a wait
// condition reads reevaluates the condition. The wait calls copies of the
// methods that report what they read, and a virtual call dispatches to the
// copy of each override.

class N;
  int v;
endclass

class C;
  N q[$];
  virtual function int sum();
    int s = 0;
    foreach (q[i])
      s += q[i].v;
    return s;
  endfunction
endclass

class D extends C;
  int extra;
  virtual function int sum();
    return extra + super.sum();
  endfunction
endclass

module top;
  C c;
  initial begin
    wait (c.sum() == 5);
    $display("done");
  end
endmodule

// The copy of C::sum reports the queue property, the queue and the property
// of each element it reads.
// CHECK: simulation.func private @[[CSUM:unit_[0-9]+]](
// CHECK-NOT: simulation.observer.managed_read
// CHECK: simulation.func private @[[CSUM]].__talos_reports_reads_0(%[[CCTX:[^:]+]]:
// CHECK: %[[QFIELD:[0-9]+]] = simulation.managed.watch field
// CHECK-NEXT: simulation.observer.managed_read %[[CCTX]], %[[QFIELD]]
// CHECK: %[[QUEUE:[0-9]+]] = simulation.managed.watch container_size
// CHECK-NEXT: simulation.observer.managed_read %[[CCTX]], %[[QUEUE]]
// CHECK: %[[VFIELD:[0-9]+]] = simulation.managed.watch field %{{[0-9]+}} : !simulation.managed_ref<i32, @__talos_class_{{[a-z0-9]+}}_N>
// CHECK-NEXT: simulation.observer.managed_read %[[CCTX]], %[[VFIELD]]

// The copy of D::sum reports its own property and calls the copy of C::sum.
// CHECK: simulation.func private @[[DSUM:unit_[0-9]+]](
// CHECK-NOT: simulation.observer.managed_read
// CHECK: simulation.func private @[[DSUM]].__talos_reports_reads_0(%[[DCTX:[^:]+]]:
// CHECK: %[[EXTRA:[0-9]+]] = simulation.managed.watch field
// CHECK-NEXT: simulation.observer.managed_read %[[DCTX]], %[[EXTRA]]
// CHECK: simulation.call @[[CSUM]].__talos_reports_reads_0(%[[DCTX]],

// Before the process evaluates the condition it starts the reports; the most
// derived class is tested first, and a null handle takes the virtual call. The
// observer gets a managed dependency to hold what the copies read.
// CHECK: simulation.func private @unit_{{[0-9]+}}(%[[PCTX:[^:]+]]:
// CHECK: simulation.observer.reads_begin %[[PCTX]]
// CHECK-NEXT: %[[HANDLE:[0-9]+]] = simulation.ref.load
// CHECK-NEXT: simulation.class.is_instance %[[HANDLE]] is @__talos_class_{{[a-z0-9]+}}_D
// CHECK: simulation.class.is_instance %[[HANDLE]] is @__talos_class_{{[a-z0-9]+}}_C
// CHECK: simulation.class.virtual_call %[[HANDLE]]
// CHECK: simulation.call @[[CSUM]].__talos_reports_reads_0(%[[PCTX]], %[[HANDLE]])
// CHECK: simulation.call @[[DSUM]].__talos_reports_reads_0(%[[PCTX]],
// CHECK: %[[NULL:[0-9]+]] = simulation.managed.watch.null
// CHECK-NEXT: simulation.observer.bind @[[OBSERVER:observer_[0-9_]+]] values({{.*}}, %[[NULL]] :

// The observer calls the same copies and needs no start of its reports.
// CHECK: simulation.func private @[[OBSERVER]](%[[OCTX:[^:]+]]:
// CHECK-NOT: simulation.observer.reads_begin
// CHECK: simulation.call @[[CSUM]].__talos_reports_reads_0(%[[OCTX]],
// CHECK: simulation.call @[[DSUM]].__talos_reports_reads_0(%[[OCTX]],

// CHECK: simulation.code_unit.decl {{[0-9]+}} in 0 function hierarchy "[[CSUM]].__talos_reports_reads_0" debug "function reporting its reads to a wait" <{internal}>
