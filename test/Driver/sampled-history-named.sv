// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The named event clocks the history. Its occurrence leaves the force
// unchanged until the next step (IEEE 1800-2023 10.6.2, 16.9.3).
module top;
  event ev;
  int x, y;
  initial begin
    force y = $past(x, 1, , @(ev));
    #2 x = 9;
    #2 ->ev;
    $strobe("%0d", y);
    #2 $strobe("%0d", y);
  end
endmodule
// CHECK: 0
// CHECK-NEXT: 9
