// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.17, 23.3.3, 25.9: a virtual interface selects the ports of
// the interface that it holds, also a port that is an event, or an array or a
// structure with events, and the other members of such a structure.
typedef struct {
  event e;
  int value;
} item_t;

interface bus (input event single, input event e[2], input item_t item,
               output event done[2]);
  always @(e[1]) $display("%0t inside", $time);
  always @(item.e) ->done[1];
endinterface

module top;
  event single, e[2], done[2][2];
  item_t item;
  bus b(single, e, item, done[1]);
  virtual bus v = b;
  initial #1 @(v.single) $display("%0t single", $time);
  initial #1 @(v.e[1]) $display("%0t array", $time);
  initial #1 @(v.item.e) $display("%0t item %0d", $time, v.item.value);
  initial #1 @(v.done[1]) $display("%0t done", $time);
  always @(done[1][1]) $display("%0t outside", $time);
  initial begin
    #2 ->single;
    #1 ->e[1];
    #1 item.value = 5;
    #1 ->item.e;
    #1 $finish(0);
  end
endmodule

// CHECK: 2 single
// CHECK-DAG: 3 inside
// CHECK-DAG: 3 array
// CHECK-DAG: 5 item 5
// CHECK-DAG: 5 done
// CHECK-DAG: 5 outside
// CHECK-NOT: {{[0-9]}} {{[a-z]}}
