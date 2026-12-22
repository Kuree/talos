// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// An input port of type event may be connected to an element of an array of
// events or to a member of a structure (IEEE 1800-2023 6.17, 15.5, 23.3.3).
// The port follows the actual when it is assigned another event.
module sub(input event e);
  always @(e) $display("sub %0t", $time);
endmodule

module top;
  event array[2];
  struct { event x; int y; } s;
  sub element(array[1]);
  sub member(s.x);
  initial begin
    // CHECK: sub 2
    #2 ->array[1];
    // CHECK-NEXT: sub 3
    #1 ->s.x;
    #1 array[1] = s.x;
    #1 $display("end");
    // CHECK-NEXT: end
    $finish(0);
  end
endmodule
