// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A derived covergroup replaces the instance of the base covergroup, also for a
// process that names only the base class, and its coverpoints may read
// variables that nothing in the base covergroup reads (IEEE 1800-2023 19.4.1).
module top;
  bit [1:0] a, b, c;
  bit clk;
  function automatic bit [1:0] f();
    return c;
  endfunction
  class Base;
    covergroup cg @(posedge clk);
      L: coverpoint a;
    endgroup
    function new();
      cg = new;
    endfunction
  endclass
  class Derived extends Base;
    covergroup extends cg;
      M: coverpoint b { bins h = {0}; }
    endgroup
    function new();
      super.new();
      cg = new;
    endfunction
  endclass
  class Last extends Derived;
    covergroup extends cg;
      N: coverpoint f() { bins h = {3}; }
    endgroup
    function new();
      super.new();
      cg = new;
    endfunction
  endclass
  function automatic void sample(Base object);
    object.cg.sample();
  endfunction
  Last object;
  initial begin
    object = new;
    a = 1;
    #1 clk = 1;
    // The clock samples 1/4, 1 and 0.
    // CHECK: 41.67
    #1 $display("%.2f", object.cg.get_inst_coverage());
    c = 3;
    sample(object);
    // CHECK-NEXT: 75.00
    $display("%.2f", object.cg.get_inst_coverage());
    $finish(0);
  end
endmodule
