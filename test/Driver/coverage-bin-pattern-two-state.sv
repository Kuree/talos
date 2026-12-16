// RUN: talos -O1 --two-state %s -o %t && %t 2>/dev/null | FileCheck %s

// IEEE 1800-2023 19.5.4, 19.5.7: a wildcard bin treats the x, z and ? bits
// of its values and transitions as both 0 and 1, so q[] makes a bin for 1000
// and one for 1100. Any other bin drops a value with x or z bits. Two-state
// execution keeps these patterns: they are part of the coverage model, not
// data, so a design of two-state variables covers the same bins as in a
// four-state run.

module top;
  bit [3:0] v;
  covergroup values;
    a: coverpoint v { wildcard bins q[] = {4'b1?00}; }
    t: coverpoint v { wildcard bins s = (4'b1?00 => 4'b0??1); }
  endgroup
  covergroup dropped;
    s: coverpoint v {
      bins x = {4'b1x00, 4'b0011};
      bins k = {4'b0001};
    }
  endgroup
  values g = new;
  dropped d = new;
  initial begin
    v = 4'b1000;
    g.sample();
    d.sample();
    v = 4'b0011;
    g.sample();
    $display("a=%0.2f t=%0.2f s=%0.2f", g.a.get_inst_coverage(),
             g.t.get_inst_coverage(), d.s.get_inst_coverage());
    #1 $finish;
  end
endmodule

// CHECK: a=50.00 t=100.00 s=0.00
