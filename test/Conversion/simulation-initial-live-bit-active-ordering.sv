// RUN: talos -emit-slang %s -o %t.slang
// RUN: talos-opt %t.slang --test-talos-native-backend='scheduler=eval sim-opt-level=3 stop-after=lowering' | FileCheck %s
// RUN: talos-opt %t.slang --test-talos-native-backend='scheduler=eval sim-opt-level=3 closed-executable=true timing=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN

// IEEE 1800-2023 9.2.1, 4.9.4: q changes in the NBA region, so an initial
// signal waiter that reads state stays a runtime process to keep Active
// ordering (the counting procedure). Both procedures get a live bit. The
// first reads only its own live bit, which no other process, VPI or dump
// accesses, so it stays a generated eval body: the only eval boundary.
// CHECK-COUNT-2: schedule.initial_live_slot
// CHECK-NOT: schedule.initial_live_slot
// PLAN-NOT: withheld actor: {{.*}}active-ordering.sv":[[# @LINE + 13]]:3)
// PLAN: withheld actor: {{.*}}active-ordering.sv":[[# @LINE + 16]]:3) reason=initial signal waiter requires Active ordering
// PLAN-NOT: withheld actor: {{.*}}active-ordering.sv":[[# @LINE + 11]]:3)
// PLAN: talos eval boundary: owner={{[0-9]+}} island=0 body=unit_{{[0-9]+}}.__talos_eval_body_0
// PLAN-NOT: talos eval boundary:

module simulation_initial_live_bit_active_ordering;
  logic clk = 0;
  logic [7:0] q = 0;
  logic x = 0;
  int count = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) q <= q + 8'd1;
  initial begin
    @(q);
    x = 1;
  end
  initial begin
    @(q);
    count = count + 1;
  end
  initial begin
    #22 x = 0;
    #30 $display("q=%0d x=%b count=%0d", q, x, count);
    $finish;
  end
endmodule
