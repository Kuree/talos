// RUN: talos -O3 %s -o %t.1 && %t.1 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2 && %t.2 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.3 && %t.3 | FileCheck %s

// The first q.push_back(...) of a run creates the queue, so the always_comb
// selects between two queue handles. Its blocks keep the numbers that the
// compute graph gave them, and the design compiles. In the 7 clock cycles
// before n is 7, ix is 0, 1, 2, 3, 0, 1, 2, and q.size() is 3 + ix where ix is
// odd (IEEE 1800-2023 7.10.2.1, 9.2.2.2): 4 + 6 + 4.
module top;
  bit clk;
  int n, ix, total, sum;
  always
    #5 clk = ~clk;
  always @(posedge clk) begin
    n <= n + 1;
    ix <= (ix + 1) % 4;
    total <= total + sum;
  end
  always_comb begin
    automatic int low[2 : 5];
    automatic bit [15 : 0] odd[0 : 3];
    sum = 0;
    odd[1] = 1;
    odd[3] = 1;
    if (odd[ix][0]) begin
      automatic int q[$];
      for (int j = 0; j < 3 + ix; j++)
        q.push_back(j);
      sum = q.size();
    end
    if (n % 5 == 0 || low[2 + ix] > 24) begin
    end
  end
  always @(posedge clk)
    if (n == 7) begin
      // CHECK: 7 14
      $display("%0d %0d", n, total);
      $finish(0);
    end
endmodule
