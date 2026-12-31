// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3: a queue, a dynamic or associative array or a class
// object changes while the variable that refers to it stays. The monitor
// displays each such change, also when the list has other arguments that read
// only plain variables.
module top;
  class C;
    int x;
    function int get();
      return x;
    endfunction
  endclass
  int q[$] = '{1}, d[] = '{5, 6}, m[int], n;
  C c = new;
  initial begin
    $monitor("%0d: n%0d q%0d %0d d%0d m%0d", $time, n, q.size(), q[0], d[1],
             m.num());
    $fmonitor(1, "%0d: N%0d x%0d", $time, n, c.get());
    #1 q.push_back(2);
    #1 q[0] = 9;
    #1 d[1] = 7;
    #1 m[3] = 1;
    #1 c.x = 4;
    #1 n = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: 0: n0 q1 1 d6 m0
// CHECK-NEXT: 0: N0 x0
// CHECK-NEXT: 1: n0 q2 1 d6 m0
// CHECK-NEXT: 2: n0 q2 9 d6 m0
// CHECK-NEXT: 3: n0 q2 9 d7 m0
// CHECK-NEXT: 4: n0 q2 9 d7 m1
// CHECK-NEXT: 5: N0 x4
// CHECK-NEXT: 6: n1 q2 9 d7 m1
// CHECK-NEXT: 6: N1 x4
// CHECK-NOT: {{^[0-9]}}
