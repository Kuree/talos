// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// resume() makes a process wait again and evaluates what it waits for. A
// function called there can kill that process. It has ended then: `wait fork`
// and await() of its parent return, its own child ends as well, and it runs no
// statement more (IEEE 1800-2023 9.6.1, 9.7).
module top;
  process waiter;
  int x;

  function automatic int watch(int value);
    if (value % 2) waiter.kill();
    return value;
  endfunction

  task automatic start();
    fork
      begin
        waiter = process::self();
        fork #100 $display("child"); join_none
        @(watch(x)) $display("woken");
      end
    join_none
    #1 waiter.suspend();
  endtask

  initial begin
    start();
    x = 1;
    waiter.resume();
    $display("%0d at %0t", waiter.status(), $time);
    wait fork;
    $display("joined at %0t", $time);

    x = 2;
    start();
    x = 3;
    waiter.resume();
    waiter.await();
    $display("%0d, awaited at %0t", waiter.status(), $time);
    x = 4;
    #200 $finish(0);
  end
  initial #50 $display("time %0t", $time);
endmodule

// CHECK: 4 at 1
// CHECK-NEXT: joined at 1
// CHECK-NEXT: 4, awaited at 2
// CHECK-NEXT: time 50
// CHECK-NOT: {{child|woken}}
