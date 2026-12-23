// An always procedure that starts by waiting for an event in a structure or
// array port of an interface, through a virtual interface, sees the event from
// time zero on (IEEE 1800-2023 15.5, 25.9).

// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

typedef struct {
  event fired;
  int value;
} item_t;

interface bus(input item_t item, input event list[2]);
endinterface

// The port of the interface has the storage of a port of the module.
module nested(input item_t item, input event list[2]);
  bus b(item, list);
  virtual bus v = b;
  always @(v.item.fired) $display("%0t nested item", $time);
endmodule

module top;
  item_t item;
  event list[2];
  bus b(item, list);
  virtual bus v = b;
  nested n(item, list);
  always @(v.item.fired) $display("%0t item", $time);
  always @(v.list[1]) $display("%0t list", $time);
  initial begin
    #1 ->item.fired;
    #1 ->list[1];
    #1 ->list[0];
    #1 ->item.fired;
    #1 $display("done");
    $finish;
  end
endmodule

// CHECK-DAG: {{^}}1 item
// CHECK-DAG: {{^}}1 nested item
// CHECK: {{^}}2 list
// CHECK-NOT: list
// CHECK-DAG: {{^}}4 item
// CHECK-DAG: {{^}}4 nested item
// CHECK: done
