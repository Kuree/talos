// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.3, 9.7: a wait condition that calls status() of a
// process, itself or through a function, is evaluated again when that status
// changes, so it watches the process's state.

module top;
  process p;
  function automatic bit ended(process x);
    return x.status() == process::FINISHED;
  endfunction
  initial begin
    fork p = process::self(); join_none
    #0 wait (p.status() == process::KILLED);
    wait (ended(p));
    $display("done");
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[P:[0-9]+]] = simulation.ref.load %arg1 : !simulation.ref<!simulation.process>
// CHECK-NEXT: simulation.process.status %[[P]]
// CHECK: %[[WATCH:[0-9]+]] = simulation.managed.watch process_state %[[P]] : !simulation.process
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg1, %[[WATCH]] :
// CHECK: %[[Q:[0-9]+]] = simulation.ref.load %arg1 : !simulation.ref<!simulation.process>
// CHECK-NEXT: %[[CALLED:[0-9]+]] = simulation.managed.watch process_state %[[Q]] : !simulation.process
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[CALLED]]
// CHECK-NEXT: simulation.process.status %[[Q]]
// CHECK-LABEL: simulation.func private @observer_
// CHECK: %[[O:[0-9]+]] = simulation.managed.watch process_state %{{[0-9]+}} : !simulation.process
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[O]]
// CHECK-NEXT: simulation.process.status
