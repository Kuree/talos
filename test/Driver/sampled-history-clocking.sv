// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 14.10, 16.9.3. Use the block event as the clock.
module top;
  bit c;
  int x, y;
  clocking cb @(posedge c); input #1step x; endclocking
  assign y = $past(x, 1, , @(cb));
  initial begin
    #2 x = 9;
    #2 c <= 1;
    $strobe("%0d", y);
    #2 $strobe("%0d", y);
  end
endmodule
// CHECK: 0
// CHECK-NEXT: 9
