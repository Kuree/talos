// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The discarded branch and the initializer both read published values.
// A write to the input between publications has no effect (16.5.1, 14.13).
module top;
  bit [3:0] a,d;
  bit clk, seen;
  int sampled,clocked;
  clocking cb @(posedge clk); input d; endclocking
  always_comb begin
    if(0) $display($sampled(a[1]));
    sampled=$time;
  end
  always_comb begin
    automatic bit t=cb.d[1];
    seen=t;
    clocked=$time;
  end
  initial begin
    #1 d=2;
    #1 clk=1; a=2;
    #1 #0 $display("%0d %0d %b",sampled,clocked,seen);
    clk=0; a=3;
    #1 d=0;
    #1 clk=1;
    #1 $display("%0d %0d %b",sampled,clocked,seen);
    $finish(0);
  end
endmodule
// CHECK: 3 2 1
// CHECK-NEXT: 3 5 0
