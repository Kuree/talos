// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// An update that took place at an earlier time does not take part in the one
// that another process schedules later: v has the value 0 already, so its
// nonblocking update to 0 is no change (IEEE 1800-2023 4.3, 9.4.2, 10.4.2).
module native_nba_consumed_stage;
  logic clk = 0;
  logic v, other, quiet;
  int wakes = 0, others = 0;
  always #5 clk = ~clk;
  always @(quiet) others++;
  always @(v) begin
    wakes++;
    $display("%0t v=%b", $time, v);
  end
  always @(posedge clk) begin
    v <= 1'b1;
    other <= ~other;
  end
  initial begin
    #9;
    fork #1; join_none
    v = ~v;
    v <= 1'b0;
    // CHECK: 5 v=1
    // CHECK-NEXT: 9 v=0
    // CHECK-NEXT: wakes=2 v=0
    #0;
    #1 $display("wakes=%0d v=%b", wakes, v);
    $finish;
  end
endmodule
