// RUN: talos -O0 --vpi=off --debug-check-wakeups %s -o %t.4
// RUN: %t.4 | FileCheck %s
// RUN: talos -O3 --vpi=off --two-state --debug-check-wakeups %s -o %t.2
// RUN: %t.2 | FileCheck %s

// A continuous assignment with a delay of zero takes effect in the Active
// region, between the clock edge and the <= that the edge has scheduled (IEEE
// 1800-2023 4.4.2, 10.3.3). The two <= to q[5] stay pending meanwhile, and wake
// the process in the NBA region (4.6(b), 9.4.2).
// CHECK: 15 woke q=00000000 w=0
// CHECK-NEXT: 30 end n=3 w=1

module top;
  bit clk, drive;
  int zero = 0, n;
  wire w;
  logic [7:0] q;
  logic [31:0] lane[16];

  assign #(zero) w = drive;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    drive = ~drive;
    n <= n + 1;
    q[5] <= 1'b1;
    q[5] <= 1'b0;
  end
  for (genvar i = 0; i < 16; i++) begin : lanes
    initial lane[i] = i + 1;
    always @(posedge clk)
      lane[i] <= {lane[i][30:0], lane[i][31] ^ lane[i][21] ^ lane[i][1]};
  end

  initial begin
    q = 0;
    #12;
    fork
      begin
        @(q[5]);
        $display("%0t woke q=%b w=%b", $time, q, w);
      end
    join_none
    #18;
    $display("%0t end n=%0d w=%b", $time, n, w);
    $finish(0);
  end
endmodule
