// RUN: %talos -O3 %s -o %t.exe
// RUN: %t.exe --converge-limit=30000 | FileCheck %s
// RUN: %talos -O0 %s -o %t.exe
// RUN: %t.exe --converge-limit=30000 | FileCheck %s
// RUN: %talos --vpi=full %s -o %t.exe
// RUN: %t.exe --converge-limit=30000 | FileCheck %s

// The runtime runs the block that reads an object, and generated code the other
// one. They wake each other and settle (IEEE 1800-2023 4.7, 9.4.2).

// CHECK: 1: 5 7 7
// CHECK-NEXT: 2: 0 0 0
// CHECK-NEXT: 3: 5 7 7
module top;
  class Box;
    int p = 1;
  endclass
  Box box = new;
  bit c;
  int a, b, t;
  always_comb begin
    t = b;
    a = 0;
    if (c) a = box.p + 4;
  end
  always_comb begin
    b = 0;
    if (c) b = a + 2;
  end
  initial for (int i = 1; i <= 3; i++) begin
    #1 c = i[0];
    #1 $display("%0d: %0d %0d %0d", i, a, b, t);
  end
endmodule
