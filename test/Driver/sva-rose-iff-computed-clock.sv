// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 9.4.2.3 and 16.9.3 (lrm-2023.txt:14957–14965,
// 26939–26945) compare against the preceding qualified edge or the default
// sampled value (25493–25494) if no earlier edge qualified.
module top;
  logic clk = 0, enable = 1, data = 0;
  int rises, raw_rises;
  always @(posedge clk) begin
    if ($rose(data, @(posedge clk iff (enable && data)))) rises++;
    if ($rose(data)) raw_rises++;
  end

  initial begin
    #1 data = 1;
    #1 clk = 1;
    #1 clk = 0; enable = 0; data = 0;
    #1 clk = 1;
    #1 clk = 0; enable = 1; data = 1;
    #1 clk = 1;
    #1 $display("iff rises=%0d raw rises=%0d", rises, raw_rises);
    $finish;
  end
endmodule

// CHECK: iff rises=1 raw rises=2
