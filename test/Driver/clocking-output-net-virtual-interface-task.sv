// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// A task and a function called through a virtual interface drive a net of the
// selected instance through a clocking output (IEEE 1800-2023 14.16, 25.9).
interface bus(input bit clk);
  wire [7:0] n, m;
  clocking cb @(posedge clk);
    output n, m;
  endclocking
  task put(int x);
    cb.n <= x;
  endtask
  function void set(int x);
    cb.m <= x;
  endfunction
endinterface

module top;
  bit clk;
  always #5 clk = !clk;
  bus a(clk), b(clk);
  virtual bus v;
  initial begin
    v = a;
    v.put(8'h11);
    v = b;
    v.put(8'h22);
    v.set(8'h33);
    @(posedge clk) #1 $display("%h %h %h %h", a.n, a.m, b.n, b.m);
    $finish;
  end
endmodule

// CHECK: 11 zz 22 33
