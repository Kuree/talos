// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Both the null test and the nested method call use the selected instance.
interface Bus;
  class Item;
    int x;
    function int next(); return x + 1; endfunction
  endclass
  class Box;
    Item item = new;
  endclass
  Box box = new;
endinterface

module top;
  Bus a(), b();
  class Sample;
    virtual Bus v;
    rand bit [7:0] value;
    constraint choose {
      if (v.box == null) value == 9;
      else value == v.box.item.next();
    }
  endclass
  Sample s = new;
  int ok;
  initial begin
    a.box = null;
    b.box.item.x = 14;
    s.v = a;
    ok = s.randomize();
    $display("%0d %0d", ok, s.value);
    s.v = b;
    ok = s.randomize();
    $display("%0d %0d", ok, s.value);
  end
endmodule
// CHECK: 1 9
// CHECK-NEXT: 1 15
