// RUN: %target_clang %target_pic -c %S/Inputs/vpi-virtual-interface-view.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

interface Link #(parameter int WIDTH = 4);
  logic [WIDTH-1:0] data;
  modport view(input data);
endinterface

module top;
  Link #(.WIDTH(8)) a(), b();
  virtual Link#(.WIDTH(8)) v = a;
  virtual Link#(.WIDTH(8)).view w;
  import "DPI-C" context function void inspect_virtual();
  initial begin
    inspect_virtual();
    v = null;
    inspect_virtual();
    v = b;
    inspect_virtual();
  end
endmodule

// CHECK: top.a top.a Link
// CHECK-NEXT: view Link
// CHECK-NEXT: top.a null Link
// CHECK-NEXT: view Link
// CHECK-NEXT: top.a top.b Link
// CHECK-NEXT: view Link
