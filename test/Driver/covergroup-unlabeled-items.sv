// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A covergroup may have several coverpoints and crosses without a label. The
// name that one of an expression gets is for reports only (IEEE 1800-2023
// 19.5), also when a label is spelled like it.
module top;
  bit [1:0] a, b;
  function automatic bit [1:0] f();
    return a;
  endfunction
  covergroup g;
    coverpoint a + b { bins low = {[0:1]}; bins high = {[2:3]}; }
    coverpoint f() { bins each[] = {[0:3]}; }
    coverpoint a;
    coverpoint b;
    cross a, b;
    cross b, a;
    g: coverpoint a[0];
    g$1: coverpoint b[0];
  endgroup
  g c = new;
  // Nor does such an item replace one of the base covergroup (19.4.1).
  class Base;
    covergroup cg;
      coverpoint b + 1 { bins each[] = {[1:10]}; }
      X: coverpoint a[0];
      Y: coverpoint b[0];
      cross X, Y;
    endgroup
    function new();
      cg = new;
    endfunction
  endclass
  class Derived extends Base;
    covergroup extends cg;
      coverpoint b + 5 { bins one = {5}; }
      cross Y, X { bins all = binsof(X); }
    endgroup
    function new();
      cg = new;
    endfunction
  endclass
  Derived d = new;
  initial begin
    // The items have 1/2, 1/4, 1/4, 1/4, 1/16, 1/16, 1/2 and 1/2 of their bins.
    // CHECK: 29.69
    a = 1;
    c.sample();
    $display("%.2f", c.get_inst_coverage());
    // Then 1/2, 2/4, 2/4, 1/4, 2/16, 2/16, 2/2 and 1/2.
    // CHECK-NEXT: 43.75
    a = 0;
    c.sample();
    $display("%.2f", c.get_inst_coverage());
    // 1/10, 1/2, 1/2, 1/4, 1 and 1.
    // CHECK-NEXT: 55.83
    d.cg.sample();
    $display("%.2f", d.cg.get_inst_coverage());
    $finish(0);
  end
endmodule
