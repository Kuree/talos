// RUN: %target_clang %target_pic -c %S/Inputs/vpi-static-event-formal.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=native -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/Inputs/vpi-static-event-formal.c

// An event that is a formal of a static task is a named event of the task, not
// of the module, and has an io decl like any other formal (IEEE 1800-2023
// 37.13, 37.27, 37.41).
module top;
  event declared, pair_actual[2];
  task work(event formal, event pair[2], int number);
    event kept;
    kept = formal;
  endtask
  import "DPI-C" context function void walk();
  initial begin
    work(declared, pair_actual, 1);
    walk();
  end
endmodule
