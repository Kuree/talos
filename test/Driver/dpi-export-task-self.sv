// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_export_task_self_impl.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 35.5.1.5, 35.8: an exported task runs on the thread of the
// import task's caller. There process::self() names that thread (9.7), which
// is running, and the task draws from the thread's generator, which the
// thread goes on drawing from once the import call returns (18.14.1); the
// reference processes draw the same numbers from the same seeds. srandom()
// on process::self() in the task reseeds that generator (18.13.3). Killing
// process::self() in an exported task ends the calling thread.
// (dpi-export-task-self-bytecode.test runs this in bytecode.)

// CHECK: same=1 running=1
// CHECK: stream=1 1 1 waiting=2
// CHECK: killed=4 trace=1
module top;
  process caller, victim;
  int unsigned drawn, after, seeded, first, second, third;
  int trace = 0, waiting, reseed = 0;
  export "DPI-C" task sv_task;
  export "DPI-C" task sv_kill_self;
  import "DPI-C" context task c_task();
  import "DPI-C" context task c_kill_self();
  task sv_task();
    process self;
    self = process::self();
    if (reseed) begin
      self.srandom(9);
      seeded = $urandom;
    end else begin
      $display("same=%0d running=%0d", self == caller,
               self.status() == process::RUNNING);
      drawn = $urandom;
      #2;
    end
  endtask
  task sv_kill_self();
    trace = trace * 10 + 1;
    process::self().kill();
    trace = trace * 10 + 9;
  endtask
  initial begin
    caller = process::self();
    caller.srandom(7);
    #1 c_task();
    after = $urandom;
    reseed = 1;
    c_task();
  end
  initial begin
    #2 waiting = caller.status();
  end
  initial begin
    process reference;
    reference = process::self();
    reference.srandom(7);
    first = $urandom;
    second = $urandom;
    reference.srandom(9);
    third = $urandom;
  end
  initial begin
    victim = process::self();
    #5 c_kill_self();
    trace = trace * 10 + 9;
  end
  initial begin
    #10 $display("stream=%0d %0d %0d waiting=%0d", drawn == first,
                 after == second, seeded == third, waiting);
    $display("killed=%0d trace=%0d", victim.status(), trace);
  end
endmodule
