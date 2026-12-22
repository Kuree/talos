// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s --implicit-check-not=gated --implicit-check-not=list

// A clocking block updates its samples before it triggers its event (IEEE
// 1800-2023 14.13), so the iff condition of a wait for the block (9.4.2.3)
// reads the samples of this clocking event: also for a block whose clocking
// event has an iff condition of its own or is a list of events.
interface bus(input bit clk);
  logic [3:0] d = 0;
  logic en = 1;
  clocking cb @(posedge clk iff en); input d; endclocking
endinterface

module top;
  bit clk, other;
  logic [3:0] d = 0;
  logic en = 1;
  bus b(clk);
  virtual bus v = b;
  always #5 clk = ~clk;
  clocking gated @(posedge clk iff en); input d; endclocking
  clocking list @(posedge clk or posedge other); input d; endclocking
  always @(gated iff gated.d[0]) $display("%0t gated %h", $time, gated.d);
  always @(list iff list.d[0]) $display("%0t list %h", $time, list.d);
  initial #7 @(v.cb iff v.cb.d == 3) $display("%0t virtual", $time);
  always @(negedge clk) begin d <= d + 1; b.d <= d + 1; end
  initial #22 other = 1;
  initial begin
    // CHECK-DAG: 15 gated 1
    // CHECK-DAG: 15 list 1
    // CHECK-DAG: 35 list 3
    // CHECK-DAG: 35 virtual
    // CHECK-DAG: 55 gated 5
    // CHECK-DAG: 55 list 5
    // CHECK: end
    #17 en = 0;
    #20 en = 1;
    #20 $display("end");
    $finish(0);
  end
endmodule
