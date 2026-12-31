// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A modport expression can name an expression of another modport (25.5.4).
interface Inner;
  logic [3:0] a = 9, b = 6;
  modport m(input .p({a, b}), output .o({a, b}));
endinterface
interface Middle(Inner.m l);
  logic [1:0] c = 2;
  modport m(input .p({c, l.p[6:1]}), output .o({c, l.o[6:1]}));
endinterface
interface Outer(Middle.m l);
  modport m(input .p(l.p[6:0]), output .o({l.o[3:0], l.o[7:4]}));
endinterface
module Use(Outer.m x);
  always_comb if ($time) $display("wait %0t %b", $time, x.p[1:0]);
  initial begin
    #1 $display("%b", x.p);
    #2 x.o = 8'hf1;
    #2 x.o[5:2] <= 4'h0;
  end
endmodule
module top;
  Inner i();
  Middle j(i);
  Outer k(j);
  Use u(k);
  // x.o is {i.a[0], i.b[3:1], c, i.a[2:1]}.
  initial begin
    #4 $display("%h%h %b", i.a, i.b, j.c);
    #2 $display("%h%h %b", i.a, i.b, j.c);
  end
endmodule

// CHECK: 0001011
// CHECK-NEXT: be 00
// CHECK-NEXT: wait 5 00
// CHECK-NEXT: b8 00
