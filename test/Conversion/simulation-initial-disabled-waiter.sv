// RUN: talos -emit-slang %s -o %t.slang
// RUN: talos-opt %t.slang --test-talos-native-backend='scheduler=eval sim-opt-level=3 stop-after=lowering' | FileCheck %s --implicit-check-not=schedule.initial_live_slot
// RUN: talos-opt %t.slang --test-talos-native-backend='scheduler=eval sim-opt-level=3 closed-executable=true timing=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN

// IEEE 1800-2023 9.6.2: disabling a named block ends its activity; a block
// that is the whole statement of an initial procedure ends the procedure
// (9.2.1). A disable can end the waiters below, which adds a control boundary
// beside their wait, so they get no live bit, and a generated eval body could
// run them after they ended. They stay runtime processes even with eval
// forced; the blocking writer of q is the only eval boundary.
// CHECK-COUNT-2: simulation.control.boundary
// PLAN-DAG: withheld actor: {{.*}}disabled-waiter.sv":[[# @LINE + 11]]:3) reason=initial procedure finishes after a signal wait without a live bit
// PLAN-DAG: withheld actor: {{.*}}disabled-waiter.sv":[[# @LINE + 13]]:3) reason=initial procedure finishes after a signal wait without a live bit
// PLAN: talos eval boundary: owner={{[0-9]+}} island=0 body=unit_{{[0-9]+}}.__talos_eval_body_0
// PLAN-NOT: talos eval boundary:

module simulation_initial_disabled_waiter;
  logic clk = 0;
  logic [7:0] q = 0;
  logic x = 0, y = 0, z = 0;
  always #5 clk = ~clk;
  always @(posedge clk) q = q + 8'd1;
  initial begin : waiter
    forever @(q) x = 1;
  end
  initial begin
    begin : inner
      forever @(q) y = 1;
    end
    z = 1;
  end
  initial begin
    #22 disable waiter;
    disable inner;
  end
  initial begin
    #30 x = 0;
    y = 0;
    #22 $display("q=%0d x=%b y=%b z=%b", q, x, y, z);
    $finish;
  end
endmodule
