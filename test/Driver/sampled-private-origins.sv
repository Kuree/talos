// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A method can serve both a private and an external receiver (16.5.1).
class Box;
  int x = 7;
  function int get(); return x; endfunction
endclass
class Holder;
  Box b = new;
endclass
module top;
  int n = 3;
  bit c;
  Box shared_box = new;
  function automatic Box make();
    Box b = new;
    return b;
  endfunction
  function automatic int f();
    Holder h = new;
    Box b, copy;
    if (n > 3) b = make(); else b = h.b;
    b.x = n;
    copy = new b;
    return 100*b.get() + 10*copy.x + shared_box.get();
  endfunction
  always @(posedge c) $display("%0d", $past(f()));
  initial repeat (3) begin
    #1 n += 2; c = 1;
    #1 c = 0;
  end
endmodule

// CHECK: 330
// CHECK-NEXT: 337
// CHECK-NEXT: 557
