// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A coverpoint expression may call a function that reads nets and variables
// that nothing else in the sampling process names, in the module or in an
// interface, also through a virtual interface (IEEE 1800-2023 19.5).
interface ifc(input wire clk);
  wire [1:0] n;
  logic [1:0] d = 0;
  assign n = d;
  function int f(int k); return n + k; endfunction
  function int h(); return clk; endfunction
endinterface
module top;
  bit clk;
  wire [1:0] m;
  logic [1:0] e = 0;
  assign m = e;
  ifc i0(clk), i1(clk);
  virtual ifc vi = i1;
  function int g(); return m; endfunction
  covergroup cg;
    a: coverpoint i0.f(1) { bins b[] = {[0:3]}; }
    b: coverpoint vi.f(1) { bins b[] = {[0:3]}; }
    c: coverpoint i0.h() { bins b[] = {0, 1}; }
    d: coverpoint g() { bins b[] = {[0:3]}; }
  endgroup
  covergroup clocked @(posedge clk);
    a: coverpoint g() { bins b[] = {[0:3]}; }
  endgroup
  cg s = new;
  clocked t = new;
  task show();
    $display("%0.1f %0.1f %0.1f %0.1f, %0.1f", s.a.get_inst_coverage(),
             s.b.get_inst_coverage(), s.c.get_inst_coverage(),
             s.d.get_inst_coverage(), t.a.get_inst_coverage());
  endtask
  initial begin
    #1 s.sample();
    // CHECK: 25.0 25.0 50.0 25.0, 0.0
    show();
    i1.d = 2;
    e = 1;
    #1 clk = 1;
    #1 s.sample();
    // CHECK-NEXT: 25.0 50.0 100.0 50.0, 25.0
    show();
    $finish(0);
  end
endmodule
