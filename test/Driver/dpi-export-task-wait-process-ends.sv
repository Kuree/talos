// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_export_task_wait_impl.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 35.5.1.5: while an exported task called at time 1 waits
// until time 7, another process runs at times 2, 4 and 5 and then ends. The
// caller, whose import call is still running the task, waits on nothing then:
// the delay it woke from at time 1 does not hide the task's wake at time 7.

// CHECK: back at 7
// CHECK: trace=23 other=3
module top;
  int trace = 0, other = 0;
  export "DPI-C" task sv_wait;
  import "DPI-C" context task c_wait();
  task sv_wait();
    #6 trace = trace * 10 + 2;
  endtask
  initial begin
    #1 c_wait();
    trace = trace * 10 + 3;
    $display("back at %0t", $time);
  end
  initial begin
    #2 other = 1;
    #2 other = 2;
    #1 other = 3;
  end
  initial #10 $display("trace=%0d other=%0d", trace, other);
endmodule
