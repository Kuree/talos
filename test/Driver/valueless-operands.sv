// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// Operands without a value of their own are legal: a stream within a stream
// (IEEE 1800-2023 11.4.14.1) and a clocking block as an event (14.10), also in
// the control of a nonblocking assignment and with iff.
module top;
  logic [3:0] b4;
  bit clk, en;
  int a, b;
  always #5 clk = ~clk;
  clocking cb @(posedge clk);
    input en;
  endclocking

  initial begin
    // CHECK: stream 1110
    b4 = {<< 2 {{<< {4'b1101}}}};
    $display("stream %b", b4);
    #12 en = 1;
  end
  // CHECK-NEXT: b 5
  // CHECK-NEXT: a 15
  initial begin
    a <= repeat (2) @(cb) 7;
    b <= @(cb) 3;
  end
  always @(a) $display("a %0t", $time);
  always @(b) $display("b %0t", $time);
  initial begin
    // CHECK-NEXT: iff 25
    #16 @(cb iff cb.en) $display("iff %0t", $time);
    $finish;
  end
endmodule
