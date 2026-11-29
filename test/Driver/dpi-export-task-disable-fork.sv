// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_export_task_wait_impl.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.6.3, 35.5.1.5: disable fork ends a forked thread whose
// import task waits in an exported task; nothing else in the design kills a
// process. The thread ends when its import call returns. The program's
// initial procedure then ends with no thread of the program left, so the
// simulation finishes at once (24.3), before the module's late thread runs.
// (dpi-export-task-disable-fork-bytecode.test runs this in bytecode.)

// CHECK-NOT: late
// CHECK: tb final trace=1 t=1
// CHECK-NOT: late
program tb;
  int trace = 0;
  export "DPI-C" task sv_wait;
  import "DPI-C" context task c_wait();
  task sv_wait();
    trace = trace * 10 + 1;
    #5 trace = trace * 10 + 9;
  endtask
  initial begin
    fork
      begin
        c_wait();
        trace = trace * 10 + 7;
      end
      #10 trace = trace * 10 + 8;
    join_none
    #1 disable fork;
  end
  final $display("tb final trace=%0d t=%0t", trace, $time);
endprogram
module top;
  tb tb_i();
  initial #20 $display("late");
endmodule
