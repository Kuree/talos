// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.17, 15.5, 23.3.3: an input port that is an array of events,
// or a structure with an event, holds the events that are connected to it,
// also through another module and where an element of an array is connected.
typedef struct {
  event e;
  int value;
} item_t;

module leaf (input event e[2], input var item_t item);
  always @(e[0]) $display("%0t %m e0", $time);
  initial wait (e[1].triggered) $display("%0t %m e1", $time);
  always @(item.e) $display("%0t %m item %0d", $time, item.value);
endmodule

module middle (input event e[2], input item_t item);
  leaf inner(e, item);
endmodule

// A port whose event nothing uses may copy the value of any expression.
module unused_event (input item_t item);
  always @(item.value) $display("%0t %m value %0d", $time, item.value);
endmodule

module top;
  event plain[2], matrix[2][2];
  item_t item, items[2];
  middle first(plain, item);
  leaf second(matrix[1], items[1]);
  bit select;
  item_t left_item, right_item;
  unused_event third(select ? left_item : right_item);
  initial begin
    #1 ->plain[0];
    #1 ->plain[1];
    #1 ->matrix[0][0];
    #1 ->matrix[1][0];
    #1 ->matrix[1][1];
    #1 item.value = 7;
    ->item.e;
    #1 items[1].value = 9;
    ->items[1].e;
    #1 right_item.value = 3;
    #1 left_item.value = 4;
    select = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: 1 top.first.inner e0
// CHECK-NEXT: 2 top.first.inner e1
// CHECK-NEXT: 4 top.second e0
// CHECK-NEXT: 5 top.second e1
// CHECK-NEXT: 6 top.first.inner item 7
// CHECK-NEXT: 7 top.second item 9
// CHECK-NEXT: 8 top.third value 3
// CHECK-NEXT: 9 top.third value 4
// CHECK-NOT: top.
