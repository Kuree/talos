// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: %t.exe --converge-limit=2000 | FileCheck %s
// RUN: talos -O0 %s -o %t.low
// RUN: %t.low | FileCheck %s

// Two blocks of the compiled clock loop wake each other in every second clock
// cycle. They settle in each of these time steps, not only in the first one
// (IEEE 1800-2023 4.7, 9.4.2).

// CHECK: 1: 1 1
// CHECK-NEXT: 2: 0 0
// CHECK-NEXT: 3: 3 3
// CHECK-NEXT: 4: 0 0
// CHECK-NEXT: 5: 5 5
// CHECK-NEXT: 6: 0 0
// CHECK-NEXT: 7: 7 7
module top;
  bit clk, c;
  int cyc, a, b;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    cyc <= cyc + 1;
    c <= ~c;
  end
  always_comb begin
    a = 0;
    for (int i = 0; i < 4; i++)
      if (c) a[i] = b[i] | cyc[i];
  end
  always_comb begin
    b = 0;
    for (int i = 0; i < 4; i++)
      if (c) b[i] = a[i] & cyc[i];
  end
  always @(negedge clk) begin
    $display("%0d: %0h %0h", cyc, a, b);
    if (cyc == 7) $finish(0);
  end
endmodule
