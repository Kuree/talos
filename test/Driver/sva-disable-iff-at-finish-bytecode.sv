// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// The time step that calls $finish makes the disable condition true. The
// attempts that are unfinished then end in that step, so they are disabled and
// neither pass nor fail (IEEE 1800-2023 16.12).
module top;
  bit clk, go;
  logic [1:0] rst;
  eventual: assert property (
      @(posedge clk) disable iff (rst[0]) s_eventually go)
    else $display("eventually");
  strong_range: assert property (
      @(posedge clk) disable iff (rst[0]) strong(1 ##[1:9] go))
    else $display("range");
  weak_range: assert property (
      @(posedge clk) disable iff (rst[0]) 1 ##[1:9] go)
    $display("weak pass"); else $display("weak");
  implication: assert property (
      @(posedge clk) disable iff (rst[0])
      (1 ##[1:2] 1) |-> strong(##[1:9] go))
    $display("implication pass"); else $display("implication");
  // Its condition stays false.
  enabled: assert property (
      @(posedge clk) disable iff (rst[1]) s_eventually go)
    else $display("enabled");
  initial begin
    repeat (2) begin
      #5 clk = 1;
      #5 clk = 0;
    end
    rst = 2'b01;
    $finish(0);
  end
  // CHECK-NOT: {{.}}
  // CHECK: enabled
  // CHECK-NEXT: enabled
  // CHECK-NEXT: rst=01
  // CHECK-NOT: {{.}}
  final $display("rst=%b", rst);
endmodule
