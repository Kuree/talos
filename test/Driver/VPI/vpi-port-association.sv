// RUN: %target_clang %target_pic -c %S/Inputs/vpi-port-association.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module leaf(.a(inner), b);
  input wire logic inner;
  input var logic b;
endmodule

module top;
  wire a = 1'b1;
  logic b = 1'b0;
  leaf named(.a(a), .b(b));
  leaf ordered(a, b);
  leaf opened(.a(), .b());
  import "DPI-C" context function void inspect_port(string path);
  initial begin
    #1;
    inspect_port("top.named");
    inspect_port("top.ordered");
    inspect_port("top.opened");
  end
endmodule

// CHECK: top.named a explicit=1 byname=1 high=vpiNet:1 low=vpiNet:1
// CHECK-NEXT: top.named b explicit=0 byname=1 high=vpiReg:0 low=vpiReg:0
// CHECK-NEXT: top.ordered a explicit=1 byname=0 high=vpiNet:1 low=vpiNet:1
// CHECK-NEXT: top.ordered b explicit=0 byname=0 high=vpiReg:0 low=vpiReg:0
// CHECK-NEXT: top.opened a explicit=1 byname=0 high=null:- low=vpiNet:z
// CHECK-NEXT: top.opened b explicit=0 byname=0 high=null:- low=vpiReg:x
