// RUN: talos -emit-sim %s -o - | talos-opt --print-op-stats -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 18.5.8: each of 32 objects reads a variable through a handle
// that may name any of them. A read does not grow with the number of objects:
// the whole program has fewer than 1000 branches and 5000 selections.
// CHECK: arith.select , {{([0-4][0-9]{3}|[0-9]{1,3})$}}
// CHECK: cf.cond_br , {{[0-9]{1,3}$}}
class Item;
  rand bit [7:0] n;
  Item previous;
  constraint c { previous != null -> n == previous.n + 8'd1; }
endclass
class List;
  rand Item items[32];
endclass
module top;
  List list;
  initial begin
    list = new;
    foreach (list.items[i]) begin
      list.items[i] = new;
      if (i > 0) list.items[i].previous = list.items[i - 1];
    end
    void'(list.randomize());
  end
endmodule
