// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 13.5.2: a wait whose function reads a class
// property through a const ref argument watches that property, the handles
// that lead to it and the containers it holds, as a wait that names it does.

module top;
  typedef struct { int x, y; } S;
  class Inner;
    int v;
  endclass
  class C;
    int v;
    S s;
    int q[$];
    Inner inner = new;
  endclass
  C o = new;

  function automatic int read(const ref int a);
    return a;
  endfunction
  function automatic int size(const ref int a[$]);
    return a.size();
  endfunction

  initial begin
    @(read(o.v)) $display("property %0d", $time);
    @(read(o.s.y)) $display("member %0d", $time);
    @(size(o.q)) $display("queue %0d", $time);
    @(read(o.inner.v)) $display("handle %0d", $time);
    wait (read(o.v) == 5) $display("wait %0d", $time);
    $finish(0);
  end
  initial begin
    #1 o.v = 1;
    #1 o.s.y = 1;
    #1 o.q.push_back(1);
    #1 begin
      Inner next = new;
      next.v = 1;
      o.inner = next;
    end
    #1 o.v = 5;
    #1 $display("missed");
    $finish(0);
  end
endmodule

// CHECK: property 1
// CHECK-NEXT: member 2
// CHECK-NEXT: queue 3
// CHECK-NEXT: handle 4
// CHECK-NEXT: wait 5
