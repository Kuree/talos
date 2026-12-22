// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A clocking input that is a net and one that is a variable are sampled
// separately, also when both have the same descriptor number.
interface ifc(input bit clk);
  logic [3:0] o;
  wire logic n;
  assign n = o[0];
  clocking cb @(posedge clk);
    input o, n;
  endclocking
endinterface

module top;
  bit clk;
  always #5 clk = !clk;
  ifc i(clk);
  virtual ifc vi = i;
  initial begin
    i.o = 3;
    #7 i.o = 4;
    // CHECK: 3 1
    #1 $display("%h %b", vi.cb.o, vi.cb.n);
    // CHECK: 4 0
    #10 $display("%h %b", vi.cb.o, vi.cb.n);
    $finish(0);
  end
endmodule
