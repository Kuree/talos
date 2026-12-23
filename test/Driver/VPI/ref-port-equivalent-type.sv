// The ref obj of a ref port that is connected to a variable of an equivalent
// type reads and writes that variable (IEEE 1800-2023 6.22.2, 23.3.3.2, 37.15).

// RUN: %target_clang %target_pic -c %S/Inputs/ref-port-equivalent-type.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

typedef struct packed {
  logic [3:0] high, low;
} halves;

module leaf (
    ref logic [7:0] value
);
  always @(value) $display("leaf %h", value);
endmodule

module top;
  halves item = 8'h52;
  leaf a (item);
  import "DPI-C" context function void access();
  initial begin
    #1 access();
    #1 $display("%h %h", item.high, item.low);
    $finish(0);
  end
endmodule

// CHECK: vpiRefObj size 8 value 52
// CHECK-NEXT: leaf 9c
// CHECK-NEXT: 9 c
