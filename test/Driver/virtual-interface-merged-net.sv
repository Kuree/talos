// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A net of an interface that a port connection merges with the net outside is
// still a member that a virtual interface handle selects (IEEE 1800-2023
// 25.9), also in an interface instantiated in the selected one.
interface sub(input bit clk, inout wire n, input logic [3:0] m);
  clocking cb @(posedge clk);
    output n;
    input m;
  endclocking
endinterface

interface ifc(input bit clk);
  wire n;
  wire [3:0] m;
  logic [3:0] d;
  assign m = d;
  sub u(clk, n, m);
endinterface

module top;
  bit clk;
  always #5 clk = !clk;
  ifc i(clk), j(clk);
  virtual ifc vi = i;
  virtual sub vs = j.u;
  initial begin
    i.d = 1;
    j.d = 2;
    #12;
    // CHECK: 0 1 z
    $display("%b %h %b", vi.u.clk, vi.u.m, vi.u.n);
    vi.u.cb.n <= 1;
    #10;
    // CHECK: 1 z 1
    $display("%b %b %h", i.n, j.n, vi.u.cb.m);
    vs.cb.n <= 0;
    vi = j;
    #10;
    // CHECK: 1 0 2
    $display("%b %b %h", i.n, j.n, vi.u.cb.m);
    // The static name and the handle drive one value, the last one.
    j.u.cb.n <= 0;
    vs.cb.n <= 1;
    #10;
    // CHECK: 1 1
    $display("%b %b", i.n, j.n);
    $finish(0);
  end
endmodule
