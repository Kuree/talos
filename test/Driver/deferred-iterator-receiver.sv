// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 7.12.2, 16.4. The assertion selects the receiver.
// The method sorts its contents at the time the action runs.
module top;
  class C;
    int q[$];
  endclass
  C o = new, p = new, old;
  int i, a[2][$];
  initial begin
    old = o;
    o.q = '{3, 8};
    p.q = '{5, 7};
    a[0] = '{4, 2};
    a[1] = '{6, 1};
    assert #0 (1) a[i++].sort() with (item);
    assert #0 (1) o.q.rsort(k) with (k);
    $display("index %0d", i);
    a[0].push_back(1);
    o = p;
    #1 $display("queues %0d %0d %0d %0d", a[0][0], a[1][0], old.q[0], p.q[0]);
  end
endmodule

// CHECK: index 1
// CHECK-NEXT: queues 1 6 8 5
