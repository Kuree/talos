// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_export_task_wait_impl.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 35.5.1.5: an exported task that waits suspends the thread
// whose import task called it, while other threads run. That thread waits
// (9.7); another thread may kill it, end it with disable fork (9.6.3), or
// suspend and resume it. A kill or disable fork ends it when its import call
// returns, here though no exported task contains a kill. Suspending the
// thread suspends the exported task it runs in; once resumed, the task's
// delay expires as usual and the thread goes on.
// (dpi-export-task-wait-control-bytecode.test runs this in bytecode.)

// CHECK: waiter=2 sleeper=3
// CHECK: trace=11195 waiter=4 sleeper=0
module top;
  process waiter, sleeper;
  int trace = 0, waiter_state;
  export "DPI-C" task sv_wait;
  import "DPI-C" context task c_wait();
  task sv_wait();
    trace = trace * 10 + 1;
    #5 trace = trace * 10 + 9;
  endtask
  initial begin
    waiter = process::self();
    c_wait();
    trace = trace * 10 + 8;
  end
  initial begin
    sleeper = process::self();
    c_wait();
    trace = trace * 10 + 5;
  end
  initial begin
    #1 waiter_state = waiter.status();
    waiter.kill();
    sleeper.suspend();
    $display("waiter=%0d sleeper=%0d", waiter_state, sleeper.status());
    #1 sleeper.resume();
  end
  initial begin
    #2 fork
      begin
        c_wait();
        trace = trace * 10 + 7;
      end
    join_none
    #1 disable fork;
  end
  initial #10 $display("trace=%0d waiter=%0d sleeper=%0d", trace,
                       waiter.status(), sleeper.status());
endmodule
