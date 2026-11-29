// RUN: talos -O3 --vpi=off --two-state %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A finite testbench prefix waits on clock edges, so the runtime runs the
// first edges of the generated clock before its loop takes over (IEEE
// 1800-2023 9.4.2). Each edge also writes the clock's port copy into the
// instance (23.3.3). A two-state image has no unknown plane to clear for it.
module dut(input logic clk_i, input logic rst_ni, output logic [7:0] q);
  always_ff @(posedge clk_i or negedge rst_ni)
    if (!rst_ni) q <= 0;
    else q <= q + 1;
endmodule

module native_periodic_bootstrap_alias_two_state;
  logic clk = 0, rst_n = 0;
  logic [7:0] q;
  dut d(.clk_i(clk), .rst_ni(rst_n), .q(q));
  initial forever #5 clk = ~clk;
  initial begin
    repeat (3) @(posedge clk);
    @(negedge clk);
    rst_n = 1;
  end
  always @(posedge clk)
    if (q == 5) begin
      $display("q=%0d t=%0t", q, $time);
      $finish;
    end
endmodule

// CHECK: q=5 t=85
