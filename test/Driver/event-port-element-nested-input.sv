// RUN: talos --std=1800-2023 --execution-tier=native -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 6.17, 23.3.3.2: a ref or output port of type event connected
// to an element of an array or a member of a structure is that event, also
// where the module passes it on to an input port of a child.
module reader(input event e);
  always @(e) $display("%0t %m", $time);
endmodule

module by_ref(ref event e);
  reader direct(e);
  deeper nested(e);
endmodule

module deeper(ref event e);
  reader inner(e);
endmodule

module by_output(output event e);
  reader direct(e);
  initial #1 ->e;
endmodule

module selected(ref event e, input bit choice);
  event own;
  reader computed(choice ? e : own);
endmodule

module top;
  event list[3];
  struct { int count; event done; } record;
  bit choice = 1;
  by_ref first(list[1]);
  by_ref second(record.done);
  by_output third(list[2]);
  selected fourth(list[0], choice);

  initial begin
    #2 ->list[1];
    #1 ->record.done;
    #1 ->list[2];
    #1 ->list[0];
    #1 $finish(0);
  end
endmodule

// CHECK-DAG: 1 top.third.direct
// CHECK-DAG: 2 top.first.direct
// CHECK-DAG: 2 top.first.nested.inner
// CHECK-DAG: 3 top.second.direct
// CHECK-DAG: 3 top.second.nested.inner
// CHECK-DAG: 4 top.third.direct
// CHECK-DAG: 5 top.fourth.computed
