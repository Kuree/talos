// RUN: %target_clang %target_pic -c %S/Inputs/vpi-assignment-operands.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  bit [7:0] n;
  bit src, v;
  wire w;
  assign w = 1'b0;

  import "DPI-C" context function void inspect_assignments();
  initial begin
    n += 2;
    assign v = src;
    deassign v;
    force w = src;
    release w;
    inspect_assignments();
  end
endmodule

// CHECK-DAG: compound rhs=2
// CHECK-DAG: vpiAssignStmt lhs=v rhs=src
// CHECK-DAG: vpiDeassign lhs=v rhs=none
// CHECK-DAG: vpiForce lhs=w rhs=src
// CHECK-DAG: vpiRelease lhs=w rhs=none
