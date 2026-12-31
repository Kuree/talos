// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// What $strobe calls can construct class objects, randomize them and write
// their properties, and can make elements for references to their arrays. A
// virtual call runs the method of the class that the object has. None of this
// changes the design (IEEE 1800-2023 4.4.2.9, 8.7, 8.12, 8.20, 18.6, 19.8).
// CHECK: 10 5 1 7 9
// CHECK-NEXT: copy 8
// CHECK-NEXT: 10 5 1 7 9
// CHECK-NEXT: copy 8
// CHECK-NEXT: after 7 0
module top;
  class Node;
    int v;
    Node next;
    int list[$], map[int];
    function new
        (int v = 0);
      this.v = v;
    endfunction
    virtual function int get
        ();
      return v;
    endfunction
  endclass
  class Counter
      extends Node;
    rand bit [3 : 0] r;
    constraint c { r inside {[3 : 5]}; }
    function new
        (int v);
      super.new(v);
      next = new(v);
    endfunction
    virtual function int get
        ();
      return++ v;
    endfunction
  endclass
  Node shared = new(7);
  Counter other = new(1);
  covergroup G;
    coverpoint shared.v;
  endgroup
  function automatic int linked
      ();
    Node head, n;
    int sum;
    for (int i = 1; i <= 4; i++) begin
      n = new;
      n.v = i;
      n.next = head;
      head = n;
    end
    for (n = head; n != null; n = n.next)
      sum += n.v;
    return sum;
  endfunction
  function automatic int copied
      ();
    Node n = new shared;
    n.v++;
    return n.v;
  endfunction
  function automatic void set
      (ref int e);
    e = 5;
  endfunction
  function automatic int elements
      ();
    Counter k = new(2);
    set(k.map[3]);
    k.next.list.push_back(k.map[3]);
    return k.next.list[0];
  endfunction
  function automatic int randomized
      ();
    Counter k = new(2);
    k.srandom(3);
    k.r.rand_mode(1);
    if (!k.randomize() || k.r < 3 || k.r > 5)
      return 0;
    k.c.constraint_mode(0);
    return k.randomize() with { r == 4; };
  endfunction
  function automatic int stopped
      ();
    G g = new;
    g.stop();
    return 9;
  endfunction
  initial begin
    if (other.get() != 2)
      $display("get");
    repeat (2) begin
      $strobe("%0d %0d %0d %0d %0d", linked(), elements(), randomized(),
              shared.get(), stopped());
      $strobe("copy %0d", copied());
      #1;
    end
    $display("after %0d %0d", shared.v, shared.map.num());
  end
endmodule
