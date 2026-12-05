// RUN: %target_clang %target_pic -c %S/Inputs/vpi-port-expression-loads.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module sink(input wire logic p);
endmodule

module source(output var logic p);
  initial p = 1;
endmodule

module top;
  wire input_net = 1'b0;
  wire output_net;
  sink consumer(!input_net);
  source producer(output_net);
  import "DPI-C" context function void inspect_connectivity();
  initial #1 inspect_connectivity();
endmodule

// CHECK: input load logical_not=1 operand=input_net
// CHECK-NEXT: input port loads=1 uses=1
// CHECK-NEXT: output port drivers=1
