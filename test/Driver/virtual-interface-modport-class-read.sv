// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 -DNONE %s -o %t.none
// RUN: not %t.none 2>&1 | FileCheck %s --check-prefix=NONE

// A modport can give a name of its own to an element of an array of handles
// (25.5.4). Each instance has its own class (25.9): a comparison with null and
// the read of a property find the object of the selected instance.
interface Bus;
  class Leaf;
    int v;
  endclass
  class Node;
    typedef enum {A, B} E;
    E e = B;
    struct {int m; Leaf leaf;} st;
    event ev;
    int n;
    logic [99:0] w;
    string s;
    int q[$], arr[4];
    Leaf leaf = new;
  endclass
  Node a[2];
  int idx;
  struct {int i; Node node;} pair;
  modport mp(input .item(a[idx]), .both(pair));
  initial a[1] = new;
endinterface

module top;
  Bus p(), q();
  virtual Bus.mp v = q;
  int y, z, calls;
  bit poke;
  bit isNull;
  // always_comb waits for the variables that it names (9.2.2.2.1).
  always_comb begin
    y = v.item == null ? -1 : v.item.n;
    if (poke) y = -2;
  end
  always @(poke, v.item != null) z = v.item != null ? v.item.arr[2] : -1;
  always @(v.item == null, poke) isNull = v.item === null;
  function automatic int twice(int n, bit valid);
    return valid ? 2 * n : 0;
  endfunction
  virtual Bus.mp list[2];
  function automatic int pick(int i);
    calls++;
    return i;
  endfunction
  // No instance is selected.
  // NONE-NOT: {{^}}read
  // NONE: virtual interface member access used a null or invalid handle
  virtual Bus.mp none;
  initial begin
`ifdef NONE
    $display("read %0d", none.item == null);
`endif
    #1 poke = 1;
    #1 poke = 0;
    #1;
    // CHECK: 1 0, -1 -1 1
    $display("%0d %0d, %0d %0d %0d", v.item == null, null != v.item, y, z,
             isNull);
    q.a[1].n = 5;
    q.a[1].arr[2] = 6;
    q.idx = 1;
    p.idx = 1;
    poke = 1;
    #1 poke = 0;
    #1;
    // CHECK-NEXT: 0 1, 5 6 0
    $display("%0d %0d, %0d %0d %0d", v.item == null, v.item != null, y, z,
             isNull);
    q.a[1].w = 100'd1 << 80;
    q.a[1].s = "q";
    q.a[1].q = '{7, 8};
    q.a[1].leaf.v = 9;
    // CHECK-NEXT: 1 q 2 8 6 9, 10
    $display("%0d %s %0d %0d %0d %0d, %0d", v.item.w[80], v.item.s,
             v.item.q.size(), v.item.q[1], v.item.arr[2], v.item.leaf.v,
             twice(v.item.n, v.item != null));
    // The types declared in the class differ between the instances too.
    q.a[1].st.m = 11;
    q.a[1].st.leaf = q.a[1].leaf;
    q.pair = '{12, q.a[1]};
    // CHECK-NEXT: B B 11 9 12 5
    $display("%p %s %0d %0d %0d %0d", v.item.e, v.item.e.name(), v.item.st.m,
             v.item.st.leaf.v, v.both.i, v.both.node.n);
    fork
      begin
        @(q.a[1].ev);
        $display("event at %0t", $time);
      end
      begin
        @(v.item.n);
        $display("n %0d at %0t", v.item.n, $time);
      end
      begin
        wait (v.item.leaf.v == 3);
        $display("leaf at %0t", $time);
      end
      begin
        @(posedge (v.item == null));
        $display("null at %0t", $time);
      end
    join_none
    // The object of another instance or element is not waited for.
    // CHECK-NEXT: event at 6
    // CHECK-NEXT: n 4 at 7
    // CHECK-NEXT: leaf at 8
    // CHECK-NEXT: null at 9
    // CHECK-NEXT: 3 3, 4 2
    #1 p.a[1].n = 3;
    -> v.item.ev;
    #1 q.a[1].n = 4;
    #1 q.a[1].leaf.v = 3;
    #1 q.idx = 0;
    #1 q.idx = 1;
    v = p;
    #1;
    list = '{p, q};
    $display("%0d %0d, %0d %0d", list[pick(0)].item.n, y,
             list[pick(1)].item.n, calls);
  end
endmodule
