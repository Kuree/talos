// RUN: talos -O2 --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s

// The runtime owns the processes that wait for a named event, and generated
// code triggers the event through it. The process wakes in the time step of
// the trigger (IEEE 1800-2023 15.5.2), and wait_order sees each trigger in its
// order (15.5.4).
// PLAN-NOT: no fast clock loop
// CHECK: single=5 element=5 ordered=2 failed=3 late=0
module event_wait_keeps_clock_loop;
  bit clk;
  int cycle, single, element, ordered, failed, late;
  int stage[8];
  event tick, tock, pair[2];
  time triggered_at;

  always #5 clk = ~clk;
  always_ff @(posedge clk) cycle <= cycle + 1;
  for (genvar i = 1; i < 8; ++i)
    always_ff @(posedge clk) stage[i] <= stage[i - 1] * 3 + cycle;

  // Cycles 2, 6, 10, 14 and 18.
  always @(posedge clk)
    if (cycle % 4 == 2) begin
      triggered_at = $time;
      ->tick;
      ->pair[1];
    end
  // `tock` follows `tick` in cycles 7 and 15, and comes without it in 0, 8, 16.
  always @(posedge clk)
    if (cycle % 8 == 7 || cycle % 8 == 0) ->tock;

  initial forever begin
    @tick single++;
    if ($time != triggered_at) late++;
  end
  initial forever begin @pair[1] element++; end
  initial forever begin
    wait_order (tick, tock) ordered++; else failed++;
    #1;
  end
  initial begin
    #202 $display(
        "single=%0d element=%0d ordered=%0d failed=%0d late=%0d",
        single, element, ordered, failed, late);
    $finish;
  end
endmodule
