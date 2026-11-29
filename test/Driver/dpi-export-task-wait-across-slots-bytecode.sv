// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_export_task_wait_impl.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos --execution-tier=bytecode %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 35.5.1.5: an exported task called at time 1 waits until
// time 3 while another process runs at time 2. Entering each of those time
// slots is progress for the import call that waits for the task, which ends
// at time 3; the call then returns to the caller.

// CHECK: back at 3
// CHECK: trace=23 other=1
module top;
  int trace = 0, other = 0;
  export "DPI-C" task sv_wait;
  import "DPI-C" context task c_wait();
  task sv_wait();
    #2 trace = trace * 10 + 2;
  endtask
  initial begin
    #1 c_wait();
    trace = trace * 10 + 3;
    $display("back at %0t", $time);
  end
  initial #2 other = 1;
  initial #10 $display("trace=%0d other=%0d", trace, other);
endmodule
