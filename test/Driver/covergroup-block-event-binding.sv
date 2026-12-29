// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --two-state %s -o %t && %t | FileCheck %s
// RUN: talos --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 19.3: a block-event covergroup constructed in a unit that
// does not itself touch the sampled design state must still capture those
// bindings for its block-event sampler.
// CHECK: 100 100

module top;
  bit clk, t;
  int b, c;
  function automatic void f(int n);
    if (n) f(0);
  endfunction
  function automatic int read_c();
    return c;
  endfunction
  covergroup cg @@(begin f);
    cp_b: coverpoint b { bins zero = {0}; }
    cp_c: coverpoint read_c() { bins seven = {7}; }
  endgroup
  cg g;
  initial g = new;
  always #5 clk = !clk;
  always @(posedge clk) b <= b + 1;
  always @(posedge clk) t = !t;
  always @(t) f(1);
  initial begin
    c = 7;
    #9 $display("%0d %0d", int'(g.cp_b.get_inst_coverage()),
                int'(g.cp_c.get_inst_coverage()));
    $finish(0);
  end
endmodule
