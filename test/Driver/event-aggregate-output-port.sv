// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O1 --vpi=full %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.5, 6.17, 23.3.3: the variable connected to an output port
// that is an array of events holds the events of the port, also for a process
// that waits from time zero and for an input port connected to the variable.
typedef struct {
  event e;
  int value;
} item_t;

module source (output event e[2]);
  initial begin
    #1 ->e[0];
    #1 ->e[1];
  end
endmodule

module middle (output event e[2]);
  source inner(e);
endmodule

// An initial value of the port reaches the variable as well.
module initialized (output item_t item = '{null, 5});
endmodule

module sink (input event e[2]);
  always @(e[0]) $display("%0t %m 0", $time);
  always @(e[1]) $display("%0t %m 1", $time);
endmodule

module top;
  event whole[2], matrix[2][2];
  source first(whole);
  middle second(matrix[1]);
  sink third(whole);
  sink fourth(matrix[1]);
  always @(matrix[1][1]) $display("%0t top", $time);
  item_t item;
  initialized fifth(item);
  initial begin
    #3 $display("%0t item %0d", $time, item.value);
    $finish(0);
  end
endmodule

// CHECK-DAG: 1 top.third 0
// CHECK-DAG: 1 top.fourth 0
// CHECK-DAG: 2 top.third 1
// CHECK-DAG: 2 top.fourth 1
// CHECK-DAG: 2 top{{$}}
// CHECK: 3 item 5
