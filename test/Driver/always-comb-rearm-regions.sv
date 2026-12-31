// RUN: talos -O0 %s -o %t.low
// RUN: %t.low | FileCheck %s
// RUN: not --status=25 %t.low +feedback --converge-limit=1000 2>&1 | FileCheck %s --check-prefix=LOOP
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: not --status=25 %t.bc +feedback --converge-limit=1000 2>&1 | FileCheck %s --check-prefix=LOOP
// RUN: talos -O3 --native-scheduler=generic %s -o %t.generic && %t.generic | FileCheck %s

// RUN: talos -O3 --execution-tier=bytecode -emit-llvm %s -o - | FileCheck %s --check-prefix=LAZY

// Only the slow path needs the first cohort token.
// LAZY-NOT: talos_rt_v1_scheduler_track_cohorts
// LAZY: define {{.*}}@main(
// LAZY-NOT: talos_rt_v1_scheduler_track_cohorts

// Each toggle pulses x. Either value makes ping rise. Both blocks must have
// rearmed before the next #0 or NBA (IEEE 1800-2023 4.4.2.2-4, 9.2.2.2).
// CHECK: missed 0
// LOOP: error: the design did not converge at time 1
module top;
  bit [7:0] x, y, result, base = 3, alt = 5;
  bit tick, active, ping, feedback;
  int hits, missed, last;
  always_comb begin
    x = base;
    if (active) x = alt;
    result = tick ? y : base;
  end
  always_comb begin
    y = base;
    if (x == 99) y = alt;
    ping = 0;
    if (x != 0) ping = 1;
  end
  always @(posedge ping) begin
    hits++;
    if (active && feedback) tick <= !tick;
  end
  initial begin
    feedback = $test$plusargs("feedback");
    #1 active = 1;
    #1 repeat (100) begin
      last = hits;
      tick = !tick;
      #0 if (hits == last) missed++;
    end
    $display("missed %0d", missed);
    $finish(0);
  end
endmodule
