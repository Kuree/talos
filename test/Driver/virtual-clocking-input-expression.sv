// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A clocking input that is an expression has the value from before the clock
// edge (IEEE 1800-2023 14.13), also when it is read through a virtual
// interface and when it reads a net.
interface ifc(input bit clk);
  logic [7:0] a = 0;
  wire [7:0] n;
  assign n = a;
  clocking cb @(posedge clk);
    input sum = a + 8'd1;
    input part = a[3:0];
    input swap = {n[3:0], n[7:4]};
    input #0 now = a + 8'd1;
  endclocking
  always @(posedge clk) a <= a + 8'h11;
endinterface

module top;
  bit clk;
  always #5 clk = !clk;
  ifc i(clk), j(clk);
  virtual ifc vi = i;
  initial begin
    j.a = 8'h80;
    // CHECK: 01 0 00 12
    #6 $display("%h %h %h %h", vi.cb.sum, vi.cb.part, vi.cb.swap, vi.cb.now);
    // CHECK: 12 1 11 23
    #10 $display("%h %h %h %h", vi.cb.sum, vi.cb.part, vi.cb.swap, vi.cb.now);
    vi = j;
    // CHECK: 92 1 19 a3
    $display("%h %h %h %h", vi.cb.sum, vi.cb.part, vi.cb.swap, vi.cb.now);
    @(vi.cb.sum);
    // CHECK: 25 a3
    $display("%0t %h", $time, vi.cb.sum);
    $finish(0);
  end
endmodule
