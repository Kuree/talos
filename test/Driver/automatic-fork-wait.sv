// RUN: %talos -O3 --vpi=off --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: %talos -O3 --vpi=off --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The nested branch shares the enclosing invocation's handle cell (6.21).
// A change of that cell retries the wait on the replacement's field (9.4.3).
// The implicit event list contains only the handle cell (9.4.2.2).
// PLAN-NOT: no fast clock loop
// CHECK: change=2 ready=0
// CHECK-NEXT: wake=12 count=1
// CHECK-NEXT: change=13 ready=1
class box;
  bit ready;
endclass

module automatic_fork_wait;
  bit clk;
  int r[24];
  box first, second;
  always #5 clk = !clk;
  for (genvar i = 0; i < 24; i++)
    always_ff @(posedge clk) r[i] <= r[i] + 1;

  task automatic check(input box b);
    fork
      begin
        fork
          begin
            wait (b.ready);
            $display("wake=%0d count=%0d", $time, r[0]);
          end
          begin
            repeat (2) @* $display("change=%0d ready=%0d", $time, b.ready);
          end
        join
      end
      begin
        #2 b = second;
        #1 first.ready = 1;
        #9 second.ready = 1;
        #1 b = first;
      end
    join
  endtask

  initial begin
    first = new;
    second = new;
    check(first);
    #1 $finish;
  end
  initial #32 $fatal(1, "lost wakeup");
endmodule
