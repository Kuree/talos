// RUN: timeout 60 %target_clang %target_pic -c %S/Inputs/vpi-variable-part-select-callback.c -I%resource_dir/include -o %t.o
// RUN: timeout 600 talos --vpi=read --execution-tier=bytecode %s %t.o -o %t.exe
// RUN: timeout 60 %t.exe | FileCheck %s

module top;
  timeunit 1ns;
  timeprecision 1ns;
  logic [7:0] data = 0;
  wire [3:0] slice;
  assign slice = data[5:2];

  import "DPI-C" context function void register_watch();

  initial begin
    #1 register_watch();
    #1 data = 8'h01;
    #1 data <= 8'h15;
    #1 data = 8'h2b;
    #1 $finish;
  end
endmodule

// CHECK: registered=1
// CHECK-NEXT: change t=3 value=5
// CHECK-NEXT: change t=4 value=a
// CHECK-NOT: change t=
