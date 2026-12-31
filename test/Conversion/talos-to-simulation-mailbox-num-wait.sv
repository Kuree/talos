// RUN: talos -emit-sim %s -o - | FileCheck %s

// The count wakes explicit waits. The instance method adds no input to always_comb.

module top;
  mailbox #(int) mb = new;
  int n;
  function automatic int count(); return mb.num(); endfunction
  always_comb n = mb.num();
  initial begin
    wait (mb.num() > 0);
    wait (count() > 1);
    $display("%0d", n);
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: simulation.managed.watch
// CHECK-NOT: simulation.managed.watch
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[MB:[0-9]+]] = simulation.ref.load %arg1
// CHECK-NEXT: simulation.mailbox.num %[[MB]]
// CHECK: %[[WATCH:[0-9]+]] = simulation.managed.watch container_size %[[MB]] : !simulation.mailbox<i32,
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg1, %[[WATCH]] :
// CHECK: %[[CALLED:[0-9]+]] = simulation.managed.watch container_size %{{[0-9]+}} : !simulation.mailbox<i32,
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[CALLED]]
// CHECK-NEXT: simulation.mailbox.num

// CHECK-LABEL: simulation.func private @observer_
// CHECK: %[[OBSERVED:[0-9]+]] = simulation.managed.watch container_size
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[OBSERVED]]
// CHECK-NEXT: simulation.mailbox.num
