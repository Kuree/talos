// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A variable can stand in several places of a modport expression. A write
// through a variable index changes only the selected bits (11.5.1, 25.5.4).
interface Bus;
  bit [3:0] a = 5, b = 0;
  logic [3:0] row[2] = '{1, 2};
  logic [1:0] c = 2, d = 1;
  modport m(output .o({a, b, a}), .e({b, row[1]}), input .p({a, b, a}), .r({2{a, {3{b[1]}}}}),
            .g({c, {4{c[4]}}, d}), .z({c, {4{a[7]}}, d}));
endinterface
module top;
  Bus i();
  virtual Bus.m x;
  int k;
  initial begin
    x = i;
    #1 k = 8; x.o[k+:2] = 2'b10; $display("%h", x.p);
    k = 1; x.o[k+:4] ^= 4'hf; $display("%h", x.p);
    k = 10; x.o[k]++; $display("%h", x.p);
    k = 2; x.o[k-:4] <= 4'b0111; k = 0;
    #1 $display("%h", x.p);
    i.b = 2;
    $display("%b %b", x.r, x.r[9:2]);
    k = 3; x.e[k+:2] = 2'b11;
    $display("%h %h %h", i.b, i.row[0], i.row[1]);
    // Copies of a bit that does not exist.
    $display("%b %b %b", x.g, x.g[7:0], x.g[6:1]);
    $display("%b %b %b", x.z, x.z[7:0], x.z[5:2]);
  end
endmodule

// CHECK: 606
// CHECK-NEXT: 818
// CHECK-NEXT: c1c
// CHECK-NEXT: b1b
// CHECK-NEXT: 10111111011111 11110111
// CHECK-NEXT: 3 1 a
// CHECK-NEXT: 10xxxx01 10xxxx01 0xxxx0
// CHECK-NEXT: 10000001 10000001 0000
