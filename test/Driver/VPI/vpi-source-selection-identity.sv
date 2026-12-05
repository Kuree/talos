// RUN: %target_clang %target_pic -c %S/Inputs/vpi-source-selection-identity.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  logic [7:0] up [2:4], down [4:2];
  int idx = 2;
  parameter logic [3:0] P = 4'b1001;
  wire [7:0] dynamic_up = up[idx];
  wire [7:0] constant_down = down[4];
  wire param_bit = P[3];
  import "DPI-C" context function void inspect_selects();
  initial begin
    up[2] = 8'h12;
    up[3] = 8'h34;
    down[4] = 8'h56;
    #1 inspect_selects();
    idx = 3;
    #1 inspect_selects();
  end
endmodule

// CHECK: dynamic_up vpiVarSelect up[2] top.up[2] index=2 constant=0 value=18
// CHECK-NEXT: constant_down vpiVarSelect down[4] top.down[4] index=4 constant=1 value=86
// CHECK-NEXT: param_bit vpiBitSelect P[3] top.P[3] index=3 constant=1 value=1
// CHECK-NEXT: dynamic_up vpiVarSelect up[3] top.up[3] index=3 constant=0 value=52
// CHECK-NEXT: constant_down vpiVarSelect down[4] top.down[4] index=4 constant=1 value=86
// CHECK-NEXT: param_bit vpiBitSelect P[3] top.P[3] index=3 constant=1 value=1
