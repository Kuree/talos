// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2: a wait condition that reads the count of a mailbox,
// itself or through a function it calls, is evaluated again when a message is
// put or taken, so it watches the mailbox's messages. A method call of a class
// object adds nothing to always_comb (9.2.2.2.1), which watches only the
// handle.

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
// CHECK: simulation.suspend.change %arg1 to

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
