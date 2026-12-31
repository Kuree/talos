// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The event-controlled update keeps the object selected when the
// assignment executes and merges only its low bits at commit (10.4.2).
interface Bus;
  class Cell; bit [7:0] x; endclass
  Cell tab[int];
endinterface
module top;
  Bus a(), b();
  virtual Bus v;
  bit clk;
  int calls;
  function automatic int pick(); return ++calls; endfunction
  initial begin
    a.tab[1] = new;
    b.tab[1] = new;
    v = a;
    v.tab[pick()].x[3:0] <= @(posedge clk) 5;
    v = b;
    #1 a.tab[1].x = 'h30;
    clk = 1;
    #1 $display("%0d %h %h", calls, a.tab[1].x, b.tab[1].x);
  end
endmodule
// CHECK: 1 35 00
