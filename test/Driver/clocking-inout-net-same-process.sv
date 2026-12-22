// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// One process may drive an inout clocking variable that is a net and read,
// wait for or react to its sample (IEEE 1800-2023 14.3, 14.13, 14.16).
interface bus(input bit clk);
  wire [7:0] n;
  clocking cb @(posedge clk);
    inout n;
  endclocking
endinterface

module top;
  bit clk;
  wire [3:0] w;
  always #5 clk = !clk;
  bus x(clk);
  clocking bidir @(posedge clk);
    inout w;
  endclocking
  initial begin
    x.cb.n <= 8;
    wait (x.cb.n === 8);
    // CHECK: 15 08
    $display("%0t %h", $time, x.cb.n);
    x.cb.n <= x.cb.n + 1;
    @(x.cb.n);
    // CHECK-NEXT: 25 09
    $display("%0t %h", $time, x.cb.n);
    bidir.w <= 4'b10z1;
    repeat (2) @(posedge clk);
    // CHECK-NEXT: 45 10z1 10z1
    #1 $display("%0t %b %b", $time - 1, bidir.w, w);
    $finish(0);
  end
endmodule
