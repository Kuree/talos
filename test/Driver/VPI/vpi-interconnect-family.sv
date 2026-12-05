// RUN: %target_clang %target_pic -c %S/Inputs/vpi-interconnect-family.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module driver(output wire [3:0] data);
  assign data = 4'b1010;
endmodule

module sink(input wire [3:0] data);
endmodule

module top;
  interconnect link;
  driver d(link);
  sink s(link);
  import "DPI-C" context function void inspect_interconnect();
  initial #1 inspect_interconnect();
endmodule

// CHECK: interconnect=1 wire=1 value=10
