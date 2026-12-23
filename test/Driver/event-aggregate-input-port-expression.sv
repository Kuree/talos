// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.17, 15.5, 23.3.3: an input port of an aggregate type with
// events may be connected to any expression. It then holds the events of the
// value, for a process that waits from time zero and for one that waits later,
// and may be copied, passed to a function and connected to another port.
typedef struct {
  event e;
  int value;
} item_t;

module waits (input item_t item);
  always @(item.e) $display("%0t %m always %0d", $time, item.value);
  initial #1 @(item.e) $display("%0t %m late", $time);
endmodule

module middle (input item_t item);
  waits inner(item);
endmodule

// Only whole values are used here, and an event of none of them.
module copies (input item_t item);
  item_t copy;
  function automatic int value_of(item_t argument);
    return argument.value;
  endfunction
  always @(item.value) begin
    copy = item;
    $display("%0t %m %0d %0d", $time, copy.value, value_of(item));
  end
endmodule

module pair (input event e[2]);
  always @(e[0]) $display("%0t %m first", $time);
endmodule

module late (input item_t item);
  initial #1 @(item.e) $display("%0t %m %0d", $time, item.value);
endmodule

module top;
  item_t left_item, right_item, items[2];
  event a, b;
  bit select, index;
  function automatic item_t pass(item_t argument);
    return argument;
  endfunction
  middle first(select ? left_item : right_item);
  copies second(select ? left_item : right_item);
  copies third(items[index]);
  pair fourth('{b, a});
  late fifth(pass(right_item));
  initial begin
    #2 right_item.value = 3;
    #1 ->right_item.e;
    #1 ->a;
    #1 ->b;
    #1 items[1] = right_item;
    #1 index = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: 2 top.second 3 3
// CHECK-DAG: 3 top.first.inner always 3
// CHECK-DAG: 3 top.first.inner late
// CHECK-DAG: 3 top.fifth 3
// CHECK: 5 top.fourth first
// CHECK-NEXT: 7 top.third 3 3
// CHECK-NOT: top.
