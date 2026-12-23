// RUN: talos --std=1800-2023 --execution-tier=native -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 14.16: a synchronous drive takes effect at the current
// clocking event only where that is the event of its own clocking block. After
// the event of one instance, a drive through a virtual interface to another
// instance waits for the clock of that instance.
interface leaf(input bit clk);
  logic [3:0] plain = 0, gated = 0;
  bit enable = 1;
  clocking cb @(posedge clk);
    output plain;
  endclocking
  clocking checked @(posedge clk iff enable);
    output gated;
  endclocking
endinterface

module top;
  bit clk;
  wire inverted = ~clk;
  leaf a(clk), b(inverted), c(clk);
  virtual leaf first = a, second = b, chosen;
  always #5 clk = ~clk;

  initial begin
    // The clock of `second` rises at time 0 as well.
    #1 @(second.cb);
    first.cb.plain <= 1;
    second.cb.plain <= 2;
    first.checked.gated <= 3;
    second.checked.gated <= 4;
    #11 chosen = a;
    @(chosen.checked);
    chosen.checked.gated <= 5;
    chosen.cb.plain <= 6;
    chosen = b;
    chosen.checked.gated <= 7;
    chosen.cb.plain <= ##0 8;
    // The same clock signal: the event of one block is that of the other.
    chosen = c;
    chosen.cb.plain <= 9;
    #20 $finish(0);
  end

  always @(a.plain) $display("%0t a.plain %0d", $time, a.plain);
  always @(b.plain) $display("%0t b.plain %0d", $time, b.plain);
  always @(c.plain) $display("%0t c.plain %0d", $time, c.plain);
  always @(a.gated) $display("%0t a.gated %0d", $time, a.gated);
  always @(b.gated) $display("%0t b.gated %0d", $time, b.gated);
endmodule

// CHECK-DAG: 10 b.plain 2
// CHECK-DAG: 10 b.gated 4
// CHECK-DAG: 15 a.plain 1
// CHECK-DAG: 15 a.gated 3
// CHECK-DAG: 25 a.gated 5
// CHECK-DAG: 25 a.plain 6
// CHECK-DAG: 25 c.plain 9
// CHECK-DAG: 30 b.gated 7
// CHECK-DAG: 30 b.plain 8
