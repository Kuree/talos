// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// wait and expect read the value of a net that a clocking block of the same
// process drives (IEEE 1800-2023 6.6, 9.4.3, 14.16, 16.17).
module top;
  logic clk = 0;
  wire q;
  wire [3:0] b;
  bit en = 1;
  clocking cb @(posedge clk);
    output #0 q;
    output #0 b;
  endclocking
  initial forever #5 clk = !clk;

  initial begin
    cb.q <= 1;
    // CHECK: q 5
    wait (q) $display("q %0t", $time);
    cb.b <= 4'b0100;
    // CHECK-NEXT: b[2] 5
    wait (b[2]) $display("b[2] %0t", $time);
    @(posedge clk);
    cb.b <= 4'b1011;
    // CHECK-NEXT: b == 15
    wait (b == 4'hb && en) $display("b == %0t", $time);
    // CHECK-NEXT: pass 35
    expect (@(posedge clk) b[1] ##1 q) $display("pass %0t", $time);
    else $display("fail %0t", $time);
    cb.q <= 0;
    // CHECK-NEXT: fail 55
    expect (@(posedge clk) !q ##1 q) $display("pass %0t", $time);
    else $display("fail %0t", $time);
    // The branch both waits for the net and drives it.
    fork
      begin
        cb.q <= 1;
        // CHECK-NEXT: fork 55
        wait (q) $display("fork %0t", $time);
      end
    join
    $finish;
  end
endmodule
