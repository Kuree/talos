// RUN: %target_clang %target_pic -c %S/Inputs/vpi-local-for.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  import "DPI-C" context function void inspect_loops();
  initial begin
    for (int i = 0; i < 2; i = i + 1) ;
    for (int i = 0; i < 3; i = i + 1) ;
    inspect_loops();
  end
endmodule

// CHECK-DAG: i < 2
// CHECK-DAG: i < 3
// CHECK: distinct=1
