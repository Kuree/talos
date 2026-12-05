// RUN: %target_clang %target_pic -c %S/Inputs/vpi-program-io.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

program Watch(input logic clock);
  import "DPI-C" context function void inspect_program();
  initial inspect_program();
endprogram

module top;
  logic clock = 1;
  Watch watch(.clock(clock));
endmodule

// CHECK: program Watch clock direction=1 expr=top.watch.clock
