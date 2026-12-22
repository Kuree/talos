// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A force overrides all drivers of a net, also the one of a clocking output
// that the same process drives. When it is released, the net has the value of
// its drivers (IEEE 1800-2023 10.6.2, 14.16).
module top;
  bit clk;
  wire [3:0] q;
  wire [3:0] w;
  clocking cb @(posedge clk);
    output q, w;
  endclocking
  task tick();
    #1 clk = 1;
    #1 clk = 0;
    $display("%b %b", q, w);
  endtask
  initial begin
    cb.q <= 1;
    cb.w <= 4'b0001;
    // CHECK: 0001 0001
    tick();
    force q = 7;
    force w[2:1] = 2'b11;
    #1;
    // CHECK-NEXT: 0111 0111
    $display("%b %b", q, w);
    cb.q <= 2;
    cb.w <= 4'b1000;
    // CHECK-NEXT: 0111 1110
    tick();
    release q;
    release w[2:1];
    #1;
    // CHECK-NEXT: 0010 1000
    $display("%b %b", q, w);
    cb.q <= 3;
    // CHECK-NEXT: 0011 1000
    tick();
    $finish(0);
  end
endmodule
