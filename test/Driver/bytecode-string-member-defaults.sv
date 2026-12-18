// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t | FileCheck %s

// IEEE 1800-2023 7.2.2: a string member's declared default holds wherever
// the struct's default arises: in static storage, nested arrays and structs,
// class properties, and container elements that a write creates or a read
// finds missing. A string is a managed handle, so the runtime stores the
// strings, and they stay alive while the collector runs at every allocation.

// CHECK: fixed a long default name|t|7
// CHECK-NEXT: nested a long default name|t|7 an outer label default
// CHECK-NEXT: class a long default name|t|7 an outer label default
// CHECK-NEXT: created a long default name|t|3
// CHECK-NEXT: missing a long default name|t|7
// CHECK-NEXT: resized a long default name|t|7 a long default name|t|7
// CHECK-NEXT: queue a long default name|t|7

typedef struct { string name = "a long default name"; string tag = "t"; int n = 7; } item_t;
typedef struct { item_t items[2]; string label = "an outer label default"; } box_t;

class holder;
  item_t item;
  box_t box;
endclass

module top;
  item_t fixed[2];
  box_t nested;
  item_t aa[int];
  item_t dynamic[];
  item_t q[$];

  function automatic string show(item_t value);
    return $sformatf("%s|%s|%0d", value.name, value.tag, value.n);
  endfunction

  task automatic churn();
    string junk[$];
    for (int i = 0; i < 200; i++)
      junk.push_back($sformatf("churned string number %0d", i));
  endtask

  initial begin
    holder h = new;
    aa[1].n = 3;
    dynamic = new[1];
    churn();
    dynamic = new[3](dynamic);
    churn();
    $display("fixed %s", show(fixed[1]));
    $display("nested %s %s", show(nested.items[1]), nested.label);
    $display("class %s %s", show(h.item), h.box.label);
    $display("created %s", show(aa[1]));
    $display("missing %s", show(aa[2]));
    $display("resized %s %s", show(dynamic[0]), show(dynamic[2]));
    $display("queue %s", show(q[4]));
  end
endmodule
