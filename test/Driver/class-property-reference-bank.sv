// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 13.5.2. Rebind the handle, then
// change the selected queue in place through an alias.
module top;
  typedef struct { int n; int q[65][$]; } S;
  class C;
    S s;
  endclass
  C o = new, p = new;
  function automatic int read(const ref int n);
    return n;
  endfunction
  function automatic int size(const ref int a[$]);
    return a.size();
  endfunction

  initial begin
    wait (read(o.s.n)) $display("scalar %0d", $time);
    @(size(o.s.q[3])) $display("queue %0d", $time);
  end
  initial begin
    p.s.n = 1;
    #2 o = p;
    #1 p.s.q[4].push_back(5);
    #1 p.s.q[3].push_back(6);
    #1 $finish(0);
  end
endmodule

// CHECK: scalar 2
// CHECK-NEXT: queue 4
