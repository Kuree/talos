// A reference to a port of a modport denotes the expression of the port, so a
// net that a module drives or reads through a modport has that driver or load
// (IEEE 1800-2023 25.5.4, 37.16, 37.46).

// RUN: %target_clang %target_pic -c %S/Inputs/net-modport-drivers.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

interface bus;
  wire [7:0] v, w;
  wire u;
  modport source(output v, w, u);
  modport part(output .low(v[3:0]), .high(w[7:4]));
  modport sink(input v, u);
endinterface

module whole(bus.source i, input d);
  assign i.w = 8'h5a;
  assign i.v[4] = d;
  assign i.v[7:6] = 2'b10;
  buf b(i.u, d);
endmodule

module parts(bus.part i, input [3:0] d);
  assign i.low = d;
  assign i.high[5] = d[0];
endmodule

module reads(bus.sink i);
  wire a, b;
  assign a = i.u;
  assign b = i.v[4];
endmodule

module top;
  bus first(), second();
  whole whole_i(first, 1'b1);
  parts parts_i(second, 4'b0011);
  reads reads_i(first);
  import "DPI-C" context function void walk();
  initial begin
    #1 $display("%b %b %b", first.v, first.w, first.u);
    $display("%b %b", second.v, second.w);
    walk();
    $finish(0);
  end
endmodule

// CHECK: 10z1zzzz 01011010 1
// CHECK-NEXT: zzzz0011 zz1zzzzz
// CHECK-NEXT: driver of top.first.w: assignment to top.first.w
// CHECK-NEXT: driver of top.first.v: assignment to top.first.v[4]
// CHECK-NEXT: driver of top.first.v: part-select 10
// CHECK-NEXT: load of top.first.v: assignment to top.reads_i.b
// CHECK-NEXT: driver of top.first.u: terminal top.first.u
// CHECK-NEXT: load of top.first.u: assignment to top.reads_i.a
// CHECK-NEXT: driver of top.second.v: part-select 0011
// CHECK-NEXT: driver of top.second.w: assignment to top.second.w[5]
