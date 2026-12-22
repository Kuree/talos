// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A constraint may call a method, or read a property, of the object that
// another method returns (IEEE 1800-2023 18.5.11).
module top;
  class Node;
    int value = 3;
    Node next;
    function Node follow(); return next; endfunction
    function Node pick(bit self);
      if (self) return this;
      return next;
    endfunction
    function int get(); return value; endfunction
  endclass
  class Chained;
    rand int y;
    int k = 6;
    function Chained me(); return this; endfunction
    function int get(); return k; endfunction
    constraint c { y == me().me().get(); }
  endclass
  class Packet;
    rand int y, z, w;
    Node node = new;
    constraint c {
      y == node.follow().get();
      z == node.follow().value;
      w == node.pick(1).get() + node.pick(0).get();
    }
  endclass
  Chained chained = new;
  Packet p = new;
  int ok;
  initial begin
    ok = chained.randomize();
    // CHECK: 1 6
    $display("%0d %0d", ok, chained.y);
    p.node.next = new;
    p.node.next.value = 11;
    ok = p.randomize();
    // CHECK-NEXT: 1 11 11 14
    $display("%0d %0d %0d %0d", ok, p.y, p.z, p.w);
    // A null object fails the call.
    p.node.next = null;
    ok = p.randomize();
    // CHECK-NEXT: 0 11
    $display("%0d %0d", ok, p.y);
  end
endmodule
