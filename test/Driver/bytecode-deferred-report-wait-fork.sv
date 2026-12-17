// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.6.1, 16.4.2: a wait fork is a flush point of the pending
// deferred reports only if it suspends the process, for a live child. The
// reports mature later in the time step.

// CHECK: no child
// CHECK-NEXT: finished child
// CHECK-NEXT: in a task
// CHECK-NEXT: end
// CHECK-NOT: {{.}}
module top;
  bit ok = 0;

  task automatic waits(string text);
    assert #0 (ok) else $display("%s", text);
    wait fork;
  endtask

  initial begin
    assert #0 (ok) else $display("no child");
    wait fork;
    #1;
    fork
      #1;
    join_none
    #2;
    assert #0 (ok) else $display("finished child");
    wait fork;
    #1 waits("in a task");
    #1;
    fork
      #0;
    join_none
    assert #0 (ok) else $display("BAD live child");
    wait fork;
    #1 $display("end");
    $finish(0);
  end
endmodule
