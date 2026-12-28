// RUN: talos -O3 --vpi=off --timescale=1ns/1ns %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode --vpi=off --timescale=1ns/1ns %s -o %t.bc.exe
// RUN: %t.bc.exe | FileCheck %s

// IEEE 1800-2023 9.7: suspend() desensitizes a waiting process to its event
// expression and its wait condition. What changes before resume() does not call
// the function in them; resume() evaluates it, and later changes count again.
module top;
  bit x;
  int evaluations, changed, held;
  process change, condition, listed;

  function automatic bit f(bit value);
    evaluations++;
    return value;
  endfunction

  initial begin
    fork
      begin
        change = process::self();
        @(f(x));
        changed = $time;
      end
      begin
        condition = process::self();
        wait (f(x));
        held = $time;
      end
      begin
        listed = process::self();
        @(posedge x or f(x));
      end
    join_none
    #1;
    change.suspend();
    condition.suspend();
    listed.suspend();
    evaluations = 0;
    #1 x = 1;
    #1 x = 0;
    #1 x = 1;
    #1;
    // CHECK: evaluations while suspended 0
    $display("evaluations while suspended %0d", evaluations);
    change.resume();
    condition.resume();
    #1;
    // CHECK-NEXT: evaluated by resume 1
    $display("evaluated by resume %0d", evaluations != 0);
    // CHECK-NEXT: resumed 0 5
    $display("resumed %0d %0d", changed, held);
    #1 x = 0;
    #1;
    // CHECK-NEXT: resumed 7 5
    $display("resumed %0d %0d", changed, held);
    // CHECK-NEXT: still suspended 1
    $display("still suspended %0d", listed.status() == process::SUSPENDED);
    $finish(0);
  end
endmodule
