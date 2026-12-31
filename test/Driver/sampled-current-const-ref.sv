// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A const ref takes the sampled value. The body sees the current d (16.5.1).
module top;
  bit clk;
  int d = 3;
  function automatic int f(const ref int x);
    return 10*x + d;
  endfunction
  assert property (@(posedge clk) f(d) == 10*d + const'(d))
    $display("pass");
  else
    $display("fail");
  always @(posedge clk)
    $display("%0d %0d", $sampled(f(d)), $sampled(const'(d)));
  initial begin
    #1 d = 9;
    #0 clk = 1;
    #1 clk = 0;
    #1 d = 4;
    #0 clk = 1;
  end
endmodule

// CHECK: 39 9
// CHECK-NEXT: pass
// CHECK-NEXT: 94 4
// CHECK-NEXT: pass
