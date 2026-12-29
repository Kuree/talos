// REQUIRES: native-elf
// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s

// Each child starts before the other signal waiters resume. The second
// #0 sees every write from the first round, regardless of peer order
// (4.4.2.3, 4.5). A join wakes its own parent (9.3.2). Neither the start
// nor the completion needs another scan of every other parent.
// CHECK: 160 880
// CHECK: talos-signal-diagnostics
// CHECK-SAME: candidate_scans={{[0-9]{1,3}|[1-3][0-9][0-9][0-9]}} scheduler_iterations=

module top;
  bit clk;
  int data[16], sums[16];
  always #5 clk = !clk;
  for (genvar i = 0; i < 16; ++i) begin
    always @(posedge clk) begin
      fork
        begin
          #0 data[i]++;
          #0;
        end
      join
      sums[i] += data[(i + 1) % 16];
    end
  end
  initial #101 begin
    $display("%0d %0d", data.sum(), sums.sum());
    $finish(0);
  end
endmodule
