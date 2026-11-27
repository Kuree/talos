// RUN: talos -emit-slang %s -o %t.slang
// RUN: talos-opt %t.slang --test-talos-native-backend='scheduler=eval sim-opt-level=3 stop-after=lowering' | FileCheck %s
// RUN: talos-opt %t.slang --test-talos-native-backend='scheduler=eval sim-opt-level=3 closed-executable=true timing=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN

// IEEE 1800-2023 9.2.1: an initial procedure executes once, and its activity
// ceases when its statement has finished. Each waiting procedure below can
// finish after its one wait on q: the first and second right after it, the
// third without reaching it, the fourth when its loop exits, and the fifth
// after an event list. Each gets a live bit, so a generated eval body, which
// the scheduler wakes on every change of q, runs its continuation only while
// the procedure waits. All five, and the blocking writer of q, are eval owners.
// CHECK-COUNT-5: schedule.initial_live_slot
// CHECK-NOT: schedule.initial_live_slot
// PLAN-COUNT-6: talos eval boundary: owner={{[0-9]+}} island=0 body=unit_{{[0-9]+}}.__talos_eval_body_0
// PLAN-NOT: talos eval boundary:

module simulation_initial_live_bit_eval;
  logic clk = 0;
  logic [7:0] q = 0;
  logic x = 0, a = 0, b = 0, e = 0, en = 0;
  int count = 0, n = 0;
  always #5 clk = ~clk;
  always @(posedge clk) q = q + 8'd1;
  initial begin
    @(q);
    x = 1;
  end
  initial begin
    @(q);
    count = count + 1;
  end
  initial begin
    if (en) @(q);
    a = 1;
  end
  initial begin
    while (n < 2) begin
      @(q);
      n = n + 1;
    end
    b = 1;
  end
  initial begin
    @(q or en);
    e = 1;
  end
  initial begin
    #22 x = 0;
    a = 0;
    b = 0;
    e = 0;
    #30 $display("q=%0d x=%b count=%0d a=%b b=%b e=%b n=%0d", q, x, count, a, b, e, n);
    $finish;
  end
endmodule
