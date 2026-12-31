// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// RUN: talos --std=1800-2023 -O0 -emit-sim %s -o - | FileCheck %s --check-prefix=IR

// IEEE 1800-2023 16.5.1, 16.12. The first attempt is canceled in a step with no
// clock edge. The sampled value of a variable can be true between two clock
// edges only until the variable changes again, so the wait for that change and
// the test at each clock edge suffice.
module top;
  bit c, reset;
  int faults;
  always #5 c = !c;
  assert property (@(posedge c) disable iff ($sampled(reset)) 1 |=> 0)
    else faults++;
  initial begin
    #6 reset = 1;
    #1 reset = 0;
    #1;
    #18 $display("%0d", faults);
    $finish(0);
  end
endmodule

// CHECK: 1
// IR-NOT: simulation.time_step.notify
// IR: simulation.func private @{{.*}}.$concurrent_cancel.
// IR: %[[DISABLE:.*]] = simulation.observer.bind @observer_{{.*}} values(%arg1, %arg2
// IR: simulation.suspend.observe %[[DISABLE]]
