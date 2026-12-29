// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --two-state %s -o %t && %t | FileCheck %s
// RUN: talos --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 8.20, 18.14.1, 19.3: covergroups with block-event controls
// constructed during static initialization (both inside classes and modules)
// must register and fire cleanly.
// CHECK: 100 100

class B;
  virtual function void f(int n); endfunction
endclass

class D extends B;
  function void f(int n);
    if (n) f(0);
  endfunction
  function int probe(); return top.b; endfunction
  covergroup cg @@(begin f);
    coverpoint probe() { bins zero = {0}; }
  endgroup
  function new(); cg = new; endfunction
endclass

module top;
  bit clk, t;
  int b;
  function automatic void m(); endfunction
  covergroup mcg @@(begin m);
    coverpoint b { bins zero = {0}; }
  endgroup
  D d = new;
  mcg mg = new;
  B o;
  initial o = d;
  always #5 clk = !clk;
  always @(posedge clk) b <= b + 1;
  always @(posedge clk) t = !t;
  always @(t) begin
    o.f(1);
    m();
  end
  initial #9 begin
    $display("%0d %0d", int'(d.cg.get_coverage()), int'(mg.get_coverage()));
    $finish(0);
  end
endmodule
