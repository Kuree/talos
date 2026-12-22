// RUN: %target_clang %target_pic -c %S/Inputs/vpi-parameter-real-default.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=native -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %S/Inputs/vpi-parameter-real-default.c

// The default of a real parameter may be an expression, such as a minus sign
// in front of a number: vpiExpr of the parameter is that operation (IEEE
// 1800-2023 6.20.2, 37.28).
module top;
  parameter real Z = -1.5;
  import "DPI-C" context function void walk();
  initial walk();
endmodule
