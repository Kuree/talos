// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 15.5.3: a wait condition reading the triggered
// state of an event that an object, an array or a function reaches is
// evaluated again when that event is triggered, on the event the condition
// names then: once the handle or the property names another event, a trigger
// of the one it named before leaves the wait waiting.

class C;
  event ev;
endclass

module top;
  C a, b, c, d;
  event e[2];
  event other;
  int i = 1;
  function automatic bit fired(); return b.ev.triggered; endfunction
  initial begin
    a = new; b = new; c = a; d = new;
    #1 wait (c.ev.triggered);
    $display("%0t handle", $time);
  end
  initial begin
    #1 wait (fired());
    $display("%0t function", $time);
  end
  initial begin
    #1 wait (e[i].triggered);
    $display("%0t array", $time);
  end
  initial begin
    #1 wait (d.ev.triggered);
    $display("%0t property", $time);
  end
  initial begin
    #3 c = b;
    #1 -> a.ev;
    -> e[0];
    #1 d.ev = other;
    #1 -> c.ev;
    #1 -> e[1];
    #1 ->> other;
    #2 $finish;
  end
endmodule

// CHECK: 6 handle
// CHECK-NEXT: 6 function
// CHECK-NEXT: 7 array
// CHECK-NEXT: 8 property
