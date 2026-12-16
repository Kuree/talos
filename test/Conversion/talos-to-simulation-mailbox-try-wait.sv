// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.3: a wait condition that calls try_peek, try_get or
// try_put of a mailbox, or try_get of a semaphore, itself or through a
// function, is evaluated again when a message or a key is put or taken, so it
// watches the mailbox's messages or the semaphore's keys.

module top;
  mailbox #(int) mb = new;
  semaphore sm = new(0);
  int v;
  function automatic bit ready(); int t; return mb.try_peek(t) > 0; endfunction
  initial begin
    wait (mb.try_get(v) != 0);
    wait (sm.try_get(1) != 0);
    wait (ready());
    $display("%0d", v);
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.mailbox.try_get
// CHECK: %[[SEMH:[0-9]+]] = simulation.ref.load %arg2
// CHECK: simulation.semaphore.try_get %[[SEMH]]
// CHECK-NEXT: %[[SEM:[0-9]+]] = simulation.managed.watch container_size %[[SEMH]] : !simulation.semaphore
// CHECK: simulation.managed.watch container_size %{{[0-9]+}} : !simulation.mailbox<i32,
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg2, %arg2, %[[SEM]] :
// CHECK: %[[CALLED:[0-9]+]] = simulation.managed.watch container_size %{{[0-9]+}} : !simulation.mailbox<i32,
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[CALLED]]
// CHECK-NEXT: simulation.mailbox.try_peek

// CHECK-LABEL: simulation.func private @observer_
// CHECK: %[[GOT:[0-9]+]] = simulation.managed.watch container_size %{{[0-9]+}} : !simulation.mailbox<i32,
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[GOT]]
// CHECK-NEXT: simulation.mailbox.try_get

// CHECK-LABEL: simulation.func private @observer_
// CHECK: %[[KEYS:[0-9]+]] = simulation.managed.watch container_size %{{[0-9]+}} : !simulation.semaphore
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[KEYS]]
// CHECK-NEXT: simulation.semaphore.try_get

// CHECK-LABEL: simulation.func private @observer_
// CHECK: %[[PEEKED:[0-9]+]] = simulation.managed.watch container_size %{{[0-9]+}} : !simulation.mailbox<i32,
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[PEEKED]]
// CHECK-NEXT: simulation.mailbox.try_peek
