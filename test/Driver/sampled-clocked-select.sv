// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Only the selected element of each packed array supplies the history
// (IEEE 1800-2023 9.2.2.2.1, 11.5.3, 16.9.3).
module top;
  bit [3:0] d;
  wire [0:3] n = d;
  bit c;
  int runs, base;
  bit a, b;
  always_comb begin
    a = $past(n[2], 1, , @(posedge c));
    b = $past(d[1], 1, , @(posedge c));
    runs++;
  end
  initial begin
    #1 c = 1;
    #1 c = 0;
    #1 base = runs;
    #1 d[2] = 1;
    #1 c = 1;
    #1 c = 0;
    #1 $display("%0d %b%b", runs - base, a, b);
    #1 d[1] = 1;
    #1 c = 1;
    #1 c = 0;
    #1 $display("%0d %b%b", runs - base, a, b);
  end
endmodule

// CHECK: 0 00
// CHECK-NEXT: 1 11
