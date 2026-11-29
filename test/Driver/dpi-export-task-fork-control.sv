// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_export_task_fork_impl.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 35.5.1.5: an exported task runs on the thread of the import
// task's caller, so its wait fork and disable fork act on that thread's child
// processes (9.6.1, 9.6.3): those the caller forked before the import call,
// and those forked in the task, which also remain the caller's children after
// the call returns. The task itself is not a child of the thread.
// - wait fork in the task waits for its own child (time 3) and for the
//   caller's earlier one (time 5);
// - disable fork in the task ends the child the caller forked before it;
// - the caller's wait fork waits for the child forked in the task (time 8);
// - a wait fork waits for a child parked in an import call whose exported
//   task waits (time 33);
// - in an exported task that a nested import call enters, wait fork waits
//   for the child the outer task forked (time 42), and disable fork ends the
//   child it forked; neither waits for nor ends the tasks, which are the
//   thread itself.
// (dpi-export-task-fork-control-bytecode.test runs this in bytecode.)

// CHECK: trace=2134567 at 8
// CHECK: parked=123 at 33
// CHECK: nested=12345 at 42
// CHECK: final trace=2134567 parked=123 nested=12345
module top;
  int trace = 0, parked = 0, nested = 0;
  export "DPI-C" task sv_wait_fork;
  export "DPI-C" task sv_disable_fork;
  export "DPI-C" task sv_fork;
  export "DPI-C" task sv_park;
  export "DPI-C" task sv_nested;
  export "DPI-C" task sv_inner;
  import "DPI-C" context task c_wait_fork();
  import "DPI-C" context task c_disable_fork();
  import "DPI-C" context task c_fork();
  import "DPI-C" context task c_park();
  import "DPI-C" context task c_nested();
  import "DPI-C" context task c_inner();
  task sv_wait_fork();
    fork
      #2 trace = trace * 10 + 2;
    join_none
    wait fork;
    trace = trace * 10 + 3;
  endtask
  task sv_disable_fork();
    disable fork;
  endtask
  task sv_fork();
    fork
      #3 trace = trace * 10 + 6;
    join_none
  endtask
  task sv_park();
    #3 parked = parked * 10 + 1;
  endtask
  task sv_nested();
    fork
      #2 nested = nested * 10 + 1;
    join_none
    c_inner();
    nested = nested * 10 + 4;
  endtask
  task sv_inner();
    wait fork;
    nested = nested * 10 + 2;
    fork
      #10 nested = nested * 10 + 9;
    join_none
    disable fork;
    nested = nested * 10 + 3;
  endtask
  initial begin
    fork
      #5 trace = trace * 10 + 1;
    join_none
    #1 c_wait_fork();
    trace = trace * 10 + 4;
    fork
      #10 trace = trace * 10 + 9;
    join_none
    c_disable_fork();
    trace = trace * 10 + 5;
    c_fork();
    wait fork;
    trace = trace * 10 + 7;
    $display("trace=%0d at %0t", trace, $time);
  end
  initial begin
    #30 fork
      begin
        c_park();
        parked = parked * 10 + 2;
      end
    join_none
    wait fork;
    parked = parked * 10 + 3;
    $display("parked=%0d at %0t", parked, $time);
  end
  initial begin
    #40 c_nested();
    nested = nested * 10 + 5;
    $display("nested=%0d at %0t", nested, $time);
  end
  initial #60 $display("final trace=%0d parked=%0d nested=%0d", trace, parked,
                       nested);
endmodule
