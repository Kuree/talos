// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Discarding a branch must retain its source reads. Neither a pure target
// nor the expression of an inner timing control contributes (9.4.2.2).
module top;
  int d,y,v,t,k,star,comb;
  initial #0 forever @* begin
    if (0) @(t) y=d;
    case (0)
      1: y=v;
      k: y=1;
    endcase
    star++;
  end
  always_comb begin
    if (0) $display("%d",d);
    comb++;
  end
  initial begin
    #1 t=1;
    #1 y=5;
    #1 $display("runs %0d %0d",star,comb);
    d=1;
    #1 v=1;
    #1 k=1;
    #1 $display("runs %0d %0d",star,comb);
    $finish(0);
  end
endmodule
// CHECK: runs 0 1
// CHECK-NEXT: runs 3 2
