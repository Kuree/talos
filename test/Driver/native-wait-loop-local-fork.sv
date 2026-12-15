// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// Each iteration of the loop declares a variable, which a process it forks
// changes while the task waits on it (IEEE 1800-2023 9.4.3). The variable
// ends with the iteration, once the forked process has ended (6.21). The
// task's own writes after the wait, to the loop index the wait also read,
// find no waiter: the task is not waiting at the wait it left (9.4.2), so the
// wait is not evaluated again with the ended variable. Nor when the write
// wakes another process's wait, whose condition calls a function that writes
// a variable the task's wait read.

module native_wait_loop_local_fork;
  int q[$] = '{1, 2};
  task automatic scalars;
    for (int k = 0; k < 3; k++) begin
      int l = 1;
      fork #2 l = 40 + k; join_none
      wait (l == 40 + k);
      $display("scalar %0d %0t", k, $time);
    end
  endtask
  task automatic queues;
    for (int k = 0; k < 3; k++) begin
      int l[$] = '{1, 2};
      fork #5 l[0] = 40 + k; join_none
      wait (l.sum() == 42 + k && q.size() == 2);
      $display("queue %0d %0t", k, $time);
      l[1] = 9;
    end
  endtask
  int kk, mm;
  function automatic int bump(int v);
    mm = mm + 1;
    return v;
  endfunction
  initial wait (bump(kk) == 100);
  task automatic nested;
    for (int k = 0; k < 3; k++) begin
      int l = 1;
      fork #7 l = 40 + k; join_none
      wait (l == 40 + k && mm >= 0);
      $display("nested %0d %0t", k, $time);
      kk = kk + 1;
    end
  endtask
  initial scalars();
  initial queues();
  initial nested();
  initial #30 $display("end");
endmodule

// CHECK: scalar 0 2
// CHECK-NEXT: scalar 1 4
// CHECK-NEXT: queue 0 5
// CHECK-NEXT: scalar 2 6
// CHECK-NEXT: nested 0 7
// CHECK-NEXT: queue 1 10
// CHECK-NEXT: nested 1 14
// CHECK-NEXT: queue 2 15
// CHECK-NEXT: nested 2 21
// CHECK-NEXT: end
