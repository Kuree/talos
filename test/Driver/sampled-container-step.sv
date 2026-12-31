// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1, 9.4.3. The queue and array change at time 2.
// The next step starts at 7, with no write to either container.
module top;
  int q[$] = '{5, 6};
  int a[] = '{7};
  int size, total, element, woke;
  always_comb begin
    size = $sampled(q.size());
    total = $sampled(q.sum());
    element = $sampled(a[0]);
  end
  initial begin
    wait ($sampled(q.size()) == 3);
    woke = $time;
  end
  initial begin
    #2 q.push_back(8);
    a[0] = 11;
    #0 $display("%0d %0d %0d", size, total, element);
    #5 #0 $display("%0d %0d %0d %0d", size, total, element, woke);
  end
endmodule

// CHECK: 2 11 7
// CHECK-NEXT: 3 19 11 7
