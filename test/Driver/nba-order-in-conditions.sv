// RUN: %talos -O2 --explain-scheduler %s -o %t 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s --check-prefix=LOOP
// RUN: %talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A condition is tested when its event occurs, so it sees the updates that took
// place before that of the event and no later one. They take place in the order
// of the assignments (IEEE 1800-2023 4.6(b), 9.4.2.3, 10.4.2, 16.12), here one
// of a process that the runtime runs and one of generated code. `level` is
// assigned after `event_` in the first instance and before it in the second.
// CHECK: first: iff=0 element=0 clocking=0 failed=3
// CHECK-NEXT: second: iff=4 element=4 clocking=4 failed=4
// The clock loop stays on. The runtime keeps its own copy of the state here,
// because the disable iff reads signals that processes assign with <=.
// PLAN-NOT: fast clock loop
// PLAN: :[[#@LINE+29]]:7: remark: the runtime keeps a second copy of the design state,{{.*}}: a disable iff reads a signal that may be written here
// PLAN-NOT: remark:
// LOOP: aot_fallbacks=0
module conditions #(parameter bit LEVEL_FIRST = 0, parameter string NAME = "")
                 (input bit clk, input int n);
  bit next, off;
  logic event_ = 0, level = 0;
  logic [3:0] levels[4];
  int iffs, elements, clockings, failed;
  int unsigned x[8];

  // The runtime runs a process that calls a task which can wait.
  task nop(); if (n > 1000000) #1; endtask
  for (genvar i = 0; i < 8; i++) begin : work
    int unsigned y = i;
    always_ff @(posedge clk) y <= {y[30:0], y[31] ^ y[3]} + i;
    always_ff @(posedge clk) x[i] <= x[i] ^ y;
  end
  initial levels[1] = 0;
  if (LEVEL_FIRST) begin : order
    initial forever begin
      @(posedge clk); nop();
      level <= n[0]; levels[1][2] <= n[0];
      next = ~next;
    end
    always @(next) event_ <= n[0];
  end else begin : order
    initial forever begin
      @(posedge clk); nop();
      event_ <= n[0];
      next = ~next;
    end
    always @(next) begin level <= n[0]; levels[1][2] <= n[0]; end
  end

  always @(posedge event_ iff level) iffs++;
  always @(posedge event_ iff levels[1][2]) elements++;
  clocking cb @(posedge event_ iff level); endclocking
  always @(cb) clockings++;
  // The two are different only between the updates.
  function automatic logic high(input logic on); return on & level; endfunction
  assert property (@(posedge clk) disable iff (event_ & ~high(1)) ##1 off)
    else failed++;
  final $display("%s: iff=%0d element=%0d clocking=%0d failed=%0d",
                 NAME, iffs, elements, clockings, failed);
endmodule
module nba_order_in_conditions;
  bit clk;
  int n;
  always #5 clk = ~clk;
  always @(negedge clk) n <= n + 1;
  conditions #(0, "first") first(clk, n);
  conditions #(1, "second") second(clk, n);
  initial #82 $finish(0);
endmodule
