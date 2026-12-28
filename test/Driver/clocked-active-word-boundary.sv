// RUN: talos -O3 -DN=63 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 -DN=64 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 -DN=65 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 -DN=66 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 -DN=127 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 -DN=128 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 -DN=129 %s -o %t && %t | FileCheck %s

// The clocked body follows N ordinary owners in the ready set. It and
// the owners it wakes run before the task resumes. Its NBA therefore
// commits first (IEEE 1800-2023 4.4.2.2-4, 4.5, 4.6(b), 10.4.2).
module top;
  bit clk;
  bit [`N-1:0] b;
  int a, seen, x, q;
  always #5 clk = !clk;
  always @(posedge clk) begin
    b = '1;
    a = 7;
    q <= q + 1;
    x <= 1;
  end
  for (genvar i = 0; i < `N; i++) begin : g
    int count;
    always @(posedge b[i]) count++;
  end

  task automatic sample;
    #0;
    seen = a + g[`N-1].count;
    x <= 2;
  endtask
  always @(posedge clk) sample();

  initial begin
    #6 $display("%0d %0d %0d", seen, x, q);
    $finish(0);
  end
endmodule

// CHECK: 8 2 1
