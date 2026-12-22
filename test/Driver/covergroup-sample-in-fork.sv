// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A branch of a fork may sample a covergroup whose coverpoints read variables
// that the branch does not name, also those of a covergroup that extends it
// (IEEE 1800-2023 9.3.2, 19.4.1, 19.8).
module top;
  bit [1:0] a = 3, b = 2;
  covergroup plain;
    A: coverpoint a;
  endgroup
  class Base;
    covergroup cg;
      A: coverpoint a;
    endgroup
    function new();
      cg = new;
    endfunction
  endclass
  class Derived extends Base;
    covergroup extends cg;
      B: coverpoint b { bins two = {2}; }
    endgroup
    function new();
      super.new();
      cg = new;
    endfunction
  endclass
  plain p = new;
  Derived d = new;
  Base base = d;
  initial begin
    fork
      p.sample();
      begin
        #1 base.cg.sample();
      end
    join
    // CHECK: 25.00 62.50
    $display("%.2f %.2f", p.get_inst_coverage(), base.cg.get_inst_coverage());
  end
endmodule
