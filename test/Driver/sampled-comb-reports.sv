// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The sampled bit still wakes always_latch. A queue behind v does not.
interface bus;
  int q[$];
endinterface

module top;
  bus a(), b();
  virtual bus v = a;
  bit x, en = 1;
  int y;
  always_latch if (en) y = v.q.size() + $sampled(x);
  initial begin
    #1 x = 1;
    #0 $display("%0d", y);
    #2 #0 $display("%0d", y);
    #1 a.q.push_back(1);
    #0 $display("%0d", y);
  end
endmodule

// CHECK: 0
// CHECK-NEXT: 1
// CHECK-NEXT: 1
