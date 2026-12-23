// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A default skew with a delay in a clocking block whose event is an event list
// or a selected bit (IEEE 1800-2023 14.3, 14.4). The compiler refused both.
module top;
  bit a, b, d;
  logic [1:0] c = 0;
  logic o = 0;
  clocking list @(posedge a or posedge b);
    default input #1step output #2;
    input d;
    output o;
  endclocking
  clocking selected @(posedge c[1]);
    default input #1;
    input d;
  endclocking
  always @(list) $display("%0t list %b", $time, list.d);
  always @(selected) $display("%0t selected %b", $time, selected.d);
  always @(o) $display("%0t o %b", $time, o);
  // CHECK: 5 list 1
  // CHECK-NEXT: 7 o 1
  // CHECK-NEXT: 10 list 0
  // CHECK-NEXT: 15 selected 1
  // CHECK-NOT: list
  initial begin
    list.o <= 1;
    #3 d = 1;
    #2 a = 1;
    d = 0;
    #5 b = 1;
    d = 1;
    #4 d = 1;
    #1 c = 2;
    d = 0;
    #5 $finish(0);
  end
endmodule
