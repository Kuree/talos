// RUN: %target_clang %target_pic -c %S/Inputs/vpi-subroutine-io.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  int value, result;
  task automatic drive(input int in_value, output int out_value, ref int ref_value);
    out_value = in_value + ref_value;
  endtask
  import "DPI-C" context function void inspect_formals();
  initial begin
    drive(1, result, value);
    inspect_formals();
  end
endmodule

// CHECK: in_value direction=1 owner=1 expr=vpiIntVar
// CHECK-NEXT: out_value direction=2 owner=1 expr=vpiIntVar
// CHECK-NEXT: ref_value direction=6 owner=1 expr=vpiRefObj
