// RUN: %talos -O3 --vpi=off --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A later merge leaves the blocked process on the original event. The next
// control selects the replacement (IEEE 1800-2023 15.5.5.1).
// PLAN-NOT: no fast clock loop
// CHECK: first=11 calls=1
// CHECK-NEXT: second=14 calls=2
class holder;
  event done;
endclass

module selected_event_identity;
  holder objects[int];
  event original, replacement;
  bit clk;
  int calls, r[24];
  always #5 clk = !clk;
  for (genvar i = 0; i < 24; i++)
    always_ff @(posedge clk) r[i] <= r[i] + 1;

  function automatic int index();
    calls++;
    return 1;
  endfunction

  initial begin
    objects[1] = new;
    original = objects[1].done;
    fork
      begin
        @(objects[index()].done);
        $display("first=%0d calls=%0d", $time, calls);
        @(objects[index()].done);
        $display("second=%0d calls=%0d", $time, calls);
      end
      begin
        #2 objects[1].done = replacement;
        #4 -> replacement;
        #5 -> original;
        #3 -> replacement;
      end
    join
    $finish;
  end
  initial #30 $fatal(1, "lost event");
endmodule
