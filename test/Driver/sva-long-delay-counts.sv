// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.9.2 (lrm-2023.txt:25983–26004) counts delay from the
// preceding sequence's endpoint. A weak sequence succeeds at end of
// simulation while a match is still possible (16.12.2, 28847–28856).
module top;
  bit clk, start = 1, short_ready, long_ready, last_ready, weak_start;
  int short_hits, long_hits, repeat_hits, prefix_misses;
  always #1 clk = ~clk;

  cover property (@(posedge clk) start ##1 short_ready) short_hits++;
  cover property (@(posedge clk) start ##64 long_ready) long_hits++;
  cover property (@(posedge clk) strong(start ##0 1'b1[*40] ##30 last_ready))
    repeat_hits++;
  assert property (@(posedge clk) weak_start ##64 1'b1)
    $display("pending weak attempt"); else prefix_misses++;

  initial begin
    #2 start = 0; short_ready = 1;
    #10 weak_start = 1;
    #116 long_ready = 1;
    #10 last_ready = 1;
    #2 $display("short=%0d long=%0d repeated=%0d misses=%0d", short_hits,
                long_hits, repeat_hits, prefix_misses);
    $finish;
  end
endmodule

// Six posedges at t=1 through t=11 miss the weak sequence's first term.
// Its 64 attempts begin at t=13 through t=139. The earliest final term is
// due at t=141, so every one is still pending at $finish at t=140.
// CHECK-NOT: pending weak attempt
// CHECK: short=1 long=1 repeated=1 misses=6
// CHECK-COUNT-64: pending weak attempt
// CHECK-NOT: pending weak attempt
