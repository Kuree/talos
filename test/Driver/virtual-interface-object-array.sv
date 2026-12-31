// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

interface Bus;
  class Cell;
    int x;
  endclass
  Cell items[];
endinterface
module top;
  Bus a(), b();
  virtual Bus v;
  longint unsigned index = 1;
  initial begin
    b.items = new[2];
    b.items[1] = new;
    v = b;
    v.items[index].x += 5;
    $display("%0d", b.items[1].x);
    // CHECK: 5
  end
endmodule
