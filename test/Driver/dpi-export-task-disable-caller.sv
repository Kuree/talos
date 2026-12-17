// RUN: %target_clang %target_pic -c %S/Inputs/dpi_export_task_disable_caller.c -I%resource_dir/include -o %t.o
// RUN: talos -O0 %s %t.o -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 35.9: an exported task that returns because a disable
// targets the import call it was called from, or a parent of that call,
// returns 1, also when it runs the disable itself. 9.6.2: the thread that
// made the import call then goes on after its disabled block or task, and
// ends only with one it inherited, as a fork child does.
module top;
  import "DPI-C" context task c_wait(int cycles);
  import "DPI-C" context task c_block();
  import "DPI-C" context task c_nest();
  export "DPI-C" task x_wait;
  export "DPI-C" task x_block;
  export "DPI-C" task x_nest;
  int after = 0;
  process child;

  task automatic x_wait(int cycles); #(cycles); endtask
  task automatic x_block(); disable top.own.block; endtask
  task automatic x_nest();
    begin : nested
      c_wait(20);
      after++;
    end
    $display("nested left t=%0t", $time);
  endtask
  task automatic called(); c_wait(30); after++; endtask
  task automatic forker();
    fork
      begin
        child = process::self();
        c_wait(40);
        after++;
      end
    join
  endtask

  // The exported task disables the block around the import call.
  // CHECK: block export=1 api=1
  // CHECK-NEXT: own t=0 value=42
  initial begin : own
    int value;
    value = 41;
    begin : block
      c_block();
      after++;
    end
    value++;
    $display("own t=%0t value=%0d", $time, value);
  end
  // Another process disables a block of the exported task that nests the call.
  // CHECK-NEXT: wait(20) export=1 api=1
  // CHECK-NEXT: nested left t=15
  // CHECK-NEXT: nest export=0 api=0
  // CHECK-NEXT: nest t=15
  initial begin
    #10 c_nest();
    $display("nest t=%0t", $time);
  end
  // Another process disables the task that makes the call.
  // CHECK-NEXT: wait(30) export=1 api=1
  // CHECK-NEXT: called t=45
  initial begin
    #40 called();
    $display("called t=%0t", $time);
  end
  // The caller is a fork child of the disabled task.
  // CHECK-NEXT: wait(40) export=1 api=1
  // CHECK-NEXT: forker t=85 child=KILLED
  initial begin
    #80 forker();
    #0 $display("forker t=%0t child=%s", $time, child.status().name());
  end
  // The same process disables the caller's task, then its outermost scope.
  // CHECK-NEXT: wait(30) export=1 api=1
  // CHECK-NEXT: end t=200 after=0
  initial begin : outermost
    #120 called();
    after++;
  end
  initial begin
    #15 disable top.x_nest.nested;
    #30 disable called;
    #40 disable forker;
    #40 disable called;
    disable outermost;
    #75 $display("end t=%0t after=%0d", $time, after);
  end
endmodule
