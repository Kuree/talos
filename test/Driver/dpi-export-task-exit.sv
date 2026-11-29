// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_export_task_exit_impl.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 35.5.1.5, 35.8: an exported task runs on the thread whose
// import task called it. A kill of that thread (9.7), by the task or by
// another thread while the task waits, ends the task and the caller, whose
// import call is still on the C stack; a $exit in an exported task (24.7),
// here called through a nested import, ends every thread of the caller's
// program, and the program's end finishes the simulation (24.3) before the
// module's late thread runs.
// (dpi-export-task-exit-bytecode.test runs this in bytecode.)

// CHECK-NOT: late
// CHECK-DAG: final top
// CHECK-DAG: tb final trace=1238 killer=4 waiter=4 leaver=4
// CHECK-NOT: late
program tb;
  int trace = 0;
  process killer, waiter, leaver;
  export "DPI-C" task sv_kill_caller;
  export "DPI-C" task sv_wait;
  export "DPI-C" task sv_nested;
  export "DPI-C" task sv_exit;
  import "DPI-C" context task c_kill_caller();
  import "DPI-C" context task c_wait();
  import "DPI-C" context task c_nested();
  import "DPI-C" context task c_exit();
  task sv_kill_caller();
    trace = trace * 10 + 1;
    killer.kill();
    trace = trace * 10 + 9;
  endtask
  task sv_wait();
    trace = trace * 10 + 2;
    #5 trace = trace * 10 + 9;
  endtask
  task sv_nested();
    trace = trace * 10 + 3;
    c_exit();
    trace = trace * 10 + 9;
  endtask
  task sv_exit();
    #1 trace = trace * 10 + 8;
    $exit;
    trace = trace * 10 + 9;
  endtask
  initial begin
    killer = process::self();
    #1 c_kill_caller();
    trace = trace * 10 + 9;
  end
  initial begin
    waiter = process::self();
    #2 c_wait();
    trace = trace * 10 + 9;
  end
  initial begin
    leaver = process::self();
    #4 waiter.kill();
    #1 c_nested();
    trace = trace * 10 + 9;
  end
  initial #7 trace = trace * 10 + 9;
  final $display("tb final trace=%0d killer=%0d waiter=%0d leaver=%0d", trace,
                 killer.status(), waiter.status(), leaver.status());
endprogram
module top;
  final $display("final top");
  initial #20 $display("late");
  tb tb_i();
endmodule
