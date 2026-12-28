// RUN: talos -O3 --native-scheduler=eval %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O0 --native-scheduler=eval %s -o %t
// RUN: %t | FileCheck %s

// The wire can be read directly. Its readers use the monitor (21.2.3),
// the current time step's event state (15.5.3) and a stochastic queue
// (20.15). Each activation preserves statement order (IEEE 1800-2023 4.6).
// CHECK: 4 4 5 6 0
module top;
  bit clk, flag;
  event e;
  int n, x, y, z, status;
  wire [31:0] w = n + 1;
  always #5 clk = !clk;
  always @(posedge clk) n <= n + 1;
  always @(posedge clk) begin
    x <= w;
    $monitoroff;
  end
  always @(posedge clk) y <= w + !e.triggered;
  always @(posedge clk) begin
    $q_add(1, n, n, status);
    z <= w + 2;
  end
  initial begin
    $q_initialize(1, 1, 10, status);
    #1 force flag = 1;
    ->e;
    #16 release flag;
    #21 $display("%0d %0d %0d %0d %0d", n, x, y, z, status);
    $finish(0);
  end
endmodule
