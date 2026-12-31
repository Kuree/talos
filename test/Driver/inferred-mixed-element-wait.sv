// RUN: talos -emit-sim -O0 %s | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.check && %t.check | FileCheck %s

// One computed wait has a trigger, two elements, a raw bit and a range
// that converts X and Z to zero (7.3.1, 9.2.2.2.1, 9.4.2).
module top;
  typedef union packed { bit [129:0] b; logic [129:0] raw; } U;
  U u;
  event e;
  bit q[$] = '{0, 0, 0};
  int runs;
  always_comb begin
    if (0) $display(u.b[129:65], u.raw[1], q[0], q[2], e.triggered);
    ++runs;
  end
  initial begin
    #1 u.raw[65] = 0;
    #1 u.raw[65] = 'z;
    #1 u.raw[5] = 1;
    #1 q[1] = 1;
    #1 $display("%0d", runs);
    u.raw[129] = 1;
    #1 u.raw[1] = 1;
    #1 q[2] = 1;
    #1 ->e;
    #1 $display("%0d", runs);
    $finish(0);
  end
endmodule
// IR: simulation.managed.watch element {{.*}} element [0, 0, 1, 2, 0, 1]
// IR: simulation.observer.bind {{.*}} direct converted 1
// IR: simulation.suspend.observe
// CHECK: 1
// CHECK-NEXT: 5
