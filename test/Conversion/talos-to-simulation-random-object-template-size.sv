// RUN: talos -emit-sim %s -o - | talos-opt --print-op-stats -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 18.5.8: 16 objects read three variables each through a handle
// that names an object outside of the call. The reads share one search for that
// object, and the whole program has fewer than 1000 branches and 5000
// selections.
// CHECK: arith.select , {{([0-4][0-9]{3}|[0-9]{1,3})$}}
// CHECK: cf.cond_br , {{[0-9]{1,3}$}}
class Item;
  rand bit [7:0] n, m, k;
  Item previous;
  constraint c {
    n != previous.n;
    m > previous.m;
    k inside {[previous.k : 255]};
  }
endclass
class List;
  rand Item items[16];
endclass
module top;
  List list;
  Item template_item;
  initial begin
    list = new;
    template_item = new;
    foreach (list.items[i]) begin
      list.items[i] = new;
      list.items[i].previous = template_item;
    end
    void'(list.randomize());
  end
endmodule
