// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The two taps carry different values of the same source (28.7, 28.8,
// 28.12.1, 28.16). The strong drives disagree. The slow one wins against
// the resistive fast one. The feedback device starts off and later returns
// the resolved value to the source, where its own drive must stop.
module top;
  bit d, back;
  wire s, u, v, equal, reduced;
  wire #3 a;
  wire #11 b;
  assign s = d;
  nmos (a, s, 1'b1);
  nmos (b, s, 1'b1);
  tran (a, u);
  tran (b, v);
  nmos (equal, u, 1'b1);
  nmos (equal, v, 1'b1);
  rnmos (reduced, u, 1'b1);
  nmos (reduced, v, 1'b1);
  rnmos (s, equal, back);

  initial begin
    #30 d = 1;
    #6 $display("%b%b %b%b", u, v, equal, reduced);
    back = 1;
    #1 $display("%b%b %b%b", u, v, equal, reduced);
    #15 $display("%b%b %b%b", u, v, equal, reduced);
    d = 0;
    #6 $display("%b%b %b%b", u, v, equal, reduced);
    #18 $display("%b%b %b%b", u, v, equal, reduced);
  end
endmodule
// CHECK: 10 x0
// CHECK-NEXT: 10 x0
// CHECK-NEXT: 11 11
// CHECK-NEXT: 01 x1
// CHECK-NEXT: 00 00
