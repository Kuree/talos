// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Time is stable from comparison to display but can change between
// comparisons (IEEE 1800-2023 4.4.2.9, 21.2.3).
module top;
  int i;
  initial begin
    $monitor("value %0d", ($time + i) / 2);
    #1;
    #1;
    #1 i = 3;
    #1 $finish(0);
  end
endmodule

// IR: simulation.monitor.current
// IR-NOT: simulation.monitor.sampled
// IR: simulation.observer.bind
// CHECK: value 0
// CHECK-NEXT: value 1
// CHECK-NEXT: value 3
