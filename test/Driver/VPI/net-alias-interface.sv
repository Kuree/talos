// The instance of an alias statement may be an interface (IEEE 1800-2023
// 10.11, 37.76).

// RUN: %target_clang %target_pic -c %S/Inputs/net-alias-interface.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

interface bus(inout wire c);
  wire y, z;
  alias z = y = c;
  if (1) begin : block
    wire q;
    alias q = z;
  end
endinterface

module top;
  wire k = 1;
  bus first(k);
  bus more[1:0](k);
  import "DPI-C" context function void walk();
  initial begin
    #1 $display("%b %b %b", first.z, more[1].y, first.block.q);
    walk();
    $finish(0);
  end
endmodule

// CHECK: 1 1 1
// CHECK-NEXT: alias lhs top.first.z rhs top.first.c instance top.first
// CHECK-NEXT: alias lhs top.first.y rhs top.first.c instance top.first
// CHECK-NEXT: alias lhs top.more[1].z rhs top.more[1].c instance top.more[1]
// CHECK-NEXT: alias lhs top.more[1].y rhs top.more[1].c instance top.more[1]
// CHECK-NEXT: alias lhs top.first.block.q rhs top.first.z instance top.first
