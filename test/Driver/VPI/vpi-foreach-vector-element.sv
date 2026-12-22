// RUN: talos --vpi=full --execution-tier=native -O3 %s -o %t
// RUN: %t | FileCheck %s

// The bits of an array element that is an int or a packed structure are one
// more dimension of the array for a foreach loop (IEEE 1800-2023 12.7.3, 20.7).
module top;
  typedef struct packed { logic [3:0] a; bit [2:0] b; } S;
  S s[2];
  byte b[3];
  int sum, count;
  initial begin
    // CHECK: 14 42
    foreach (s[i, j]) begin count++; sum += j; end
    $display("%0d %0d", count, sum);
    // CHECK-NEXT: 24
    count = 0;
    foreach (b[i, j]) count++;
    $display("%0d", count);
  end
endmodule
