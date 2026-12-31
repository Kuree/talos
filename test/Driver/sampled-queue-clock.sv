// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A tick with the declaration value does not change the history. An
// equal queue assignment does not wake either reader (9.4.2, 16.9.3).
module top;
  bit c;
  int q[$] = {4, 5};
  int n, y, m, z;
  always_comb begin
    y = $past(q[0], 1, , @(posedge c));
    n++;
  end
  always_comb begin
    z = $sampled(q[0]);
    m++;
  end
  initial begin
    #1 q = {4, 5};
    #1 c = 1;
    #1 c = 0;
    #1 $display("%0d %0d %0d %0d", y, n, z, m);
    #1 q = {8, 5};
    #1 c = 1;
    #0 $display("%0d %0d %0d %0d", y, n, z, m);
    #1 c = 0;
    #1 q = {8, 5};
    #1 c = 1;
    #1 #0 $display("%0d %0d %0d %0d", y, n, z, m);
  end
endmodule

// CHECK: 4 1 4 1
// CHECK-NEXT: 4 1 8 2
// CHECK-NEXT: 8 2 8 2
