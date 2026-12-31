// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t
// RUN: %t | FileCheck %s

// The actual parameters distinguish the interface types, including the
// classes they declare and both kinds of constructor (25.9).
interface Bus #(parameter int W = 4);
  class Data;
    bit [W-1:0] value;
  endclass
  class Cell;
    Data d;
    function new(); d = new; endfunction
  endclass
  Cell obj = new;
endinterface
module top;
  Bus #(4) a();
  Bus #(12) b();
  virtual Bus #(4) v;
  virtual Bus #(12) w;
  initial begin
    v = a;
    w = b;
    v.obj.d.value = '1;
    w.obj.d.value = '1;
    $display("%h %h", a.obj.d.value, b.obj.d.value);
    // CHECK: f fff
  end
endmodule
