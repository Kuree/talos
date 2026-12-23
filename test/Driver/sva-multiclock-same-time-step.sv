// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.13.1, 16.13.2: the ticks of clocks in one time step are
// simultaneous, also when a port, a continuous assignment, a procedure or a
// gate delays an edge by some region iterations. Each multiclocked property
// here therefore agrees with the singly clocked one beside it: ##1 and |=> move
// to a later time step, and ##0 and |-> accept a tick of the same time step
// that came first.
// CHECK-NOT: BAD
// CHECK: checked 34

interface ifc(input logic clk); endinterface
module top;
  logic clk=0; always #5 clk=~clk;
  ifc i(clk), j(clk);
  wire w1=clk; logic w2; always_comb w2=w1; wire w3 = w2 & 1'b1;
  logic x=0,y=0,z=0; logic [31:0] lx=32'hb6d35a9c, ly=32'h5cd9b36e, lz=32'he73b5d9a;
  always @(negedge clk) begin x=lx[0]; y=ly[0]; z=lz[0]; lx>>=1; ly>>=1; lz>>=1; end
  int c[40];
  `define C(n,a,b) cover property(a) c[n]++; cover property(b) c[n+1]++;
  `C(0, @(posedge clk) x ##1 @(posedge w3) y, @(posedge clk) x ##1 y)
  `C(2, @(posedge w3) x ##1 @(posedge clk) y, @(posedge clk) x ##1 y)
  `C(4, @(posedge clk) x ##0 @(posedge w3) y, @(posedge clk) x ##0 y)
  `C(6, @(posedge w3) x ##0 @(posedge clk) y, @(posedge clk) x ##0 y)
  `C(8, @(posedge clk) x ##1 @(posedge w3) y ##1 @(posedge w1) z, @(posedge clk) x ##1 y ##1 z)
  `C(10, @(posedge w3) x ##0 @(posedge w1) y ##1 @(posedge clk) z, @(posedge clk) x ##0 y ##1 z)
  `C(12, @(posedge w3) x ##1 @(posedge clk) y ##0 @(posedge i.clk) z, @(posedge clk) x ##1 y ##0 z)
  `C(14, @(posedge i.clk) x ##1 @(posedge j.clk) y, @(posedge clk) x ##1 y)
  `define A(n,a,b) assert property(a) else c[n]++; assert property(b) else c[n+1]++;
  `A(16, @(posedge clk) x |=> @(posedge w3) y, @(posedge clk) x |=> y)
  `A(18, @(posedge w3) x |=> @(posedge clk) y, @(posedge clk) x |=> y)
  `A(20, @(posedge clk) x |-> @(posedge w3) y, @(posedge clk) x |-> y)
  `A(22, @(posedge w3) x |-> @(posedge clk) y, @(posedge clk) x |-> y)
  `A(24, @(posedge w1) x |=> (@(posedge w3) y) and (@(posedge clk) z), @(posedge clk) x |=> y && z)
  `A(26, @(posedge w3) x ##1 @(posedge clk) y |-> @(posedge w1) z ##1 @(posedge w3) x, @(posedge clk) x ##1 y |-> z ##1 x)
  property pl; logic v; @(posedge clk) (x, v=y) |=> @(posedge w3) z == v; endproperty
  property ps; logic v; @(posedge clk) (x, v=y) |=> z == v; endproperty
  `A(28, pl, ps)
  property ql; logic v; @(posedge w3) (x, v=y) |-> @(posedge clk) z == v; endproperty
  property qs; logic v; @(posedge clk) (x, v=y) |-> z == v; endproperty
  `A(30, ql, qs)
  sequence rl; logic v; @(posedge w3) (x, v=y) ##1 @(posedge clk) (z == v) ##1 @(posedge w3) z; endsequence
  sequence rs; logic v; @(posedge clk) (x, v=y) ##1 (z == v) ##1 z; endsequence
  `C(32, rl, rs)
  initial begin #340; for(int k=0;k<34;k+=2) if (c[k]!=c[k+1] || c[k]<5) $display("%0d: %0d %0d BAD",k,c[k],c[k+1]); $display("checked 34"); $finish(0); end
endmodule
