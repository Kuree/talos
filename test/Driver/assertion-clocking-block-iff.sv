// RUN: talos -O3 -Wno-seq-no-match %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// The clock of an assertion may be a clocking block event with a condition that
// is an input of the block or any other expression. The event follows the update
// of the inputs (IEEE 1800-2023 14.13), and occurs only when the
// condition is true then (9.4.2.3).
module top;
  logic clk = 0, y = 0, d = 0, g = 0;
  int v = 0;
  int plain, both, negated, off, rose, past, matched, waits, until_, unbounded,
      once, expected;
  always #5 clk = ~clk;  // Rises at 5, 15, 25, ...
  always @(negedge clk) v++;
  clocking cb @(posedge clk); input y, d; endclocking
  cover property (@(cb iff cb.y) 1) plain++;
  assert property (@(cb iff (cb.y && !g)) 0) else both++;
  assert property (@(cb iff !cb.y) d |=> 0) else negated++;
  assert property (@(cb iff cb.y) disable iff (g) d ##1 1 |-> 0) else off++;
  cover property (@(cb iff cb.y) $rose(d)) rose++;
  cover property (@(cb iff cb.y) $past(v) == 2) past++;
  cover property (@(cb iff cb.y) d until !d) until_++;
  cover property (@(cb iff cb.y) d ##[1:$] !d) unbounded++;
  sequence twice; @(cb iff cb.y) d ##1 d; endsequence
  always @(twice) matched++;
  always @(cb iff cb.y) waits++;
  initial cover property (@(cb iff cb.y) !d) once++;
  initial expect (@(cb iff cb.y) ##[0:5] d) expected = $time;
  // The condition holds at 15, 25, 35, 65 and 75, and d at 25, 35, 45 and 55.
  initial begin
    #12 y = 1;
    #10 d = 1;
    #16 y = 0;
    #20 d = 0; y = 1; g = 1;
    // CHECK: 5 3 1 1 1 1 5 2 1 5 1 25
    #20 $display("%0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d", plain, both,
                 negated, off, rose, past, until_, unbounded, matched, waits,
                 once, expected);
    $finish(0);
  end
endmodule
