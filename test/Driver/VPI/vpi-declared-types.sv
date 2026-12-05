// RUN: %target_clang %target_pic -c %S/Inputs/vpi-declared-types.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  int signed_value = -3;
  int unsigned unsigned_value = 7;
  typedef enum logic [1:0] {RED = 1, GREEN = 2} color_t;
  typedef color_t color_alias_t;
  typedef color_alias_t color_second_alias_t;
  color_second_alias_t color;
  typedef int row_t [2:4][7:5];
  row_t row;
  import "DPI-C" context function void inspect_types();
  initial inspect_types();
endmodule

// CHECK: signed=1 unsigned=0 initializer=-3
// CHECK-NEXT: enums distinct=1 alias=color_alias_t first=RED:1 second=GREEN:2 same_members=1
// CHECK-NEXT: row outer=2:4 inner=7:5
