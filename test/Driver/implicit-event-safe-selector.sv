// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The index wakes the block once. Arming the wait never calls pick.
class C;
  int x;
endclass
module top;
  C a = new, b = new;
  bit i;
  int calls;
  function automatic C pick(C u, C v, bit k);
    if (k) return v;
    return u;
  endfunction
  initial #0 forever @* begin
    ++calls;
    $display("at %0d values %0d %0d", $time, pick(a,b,i).x, (i ? b : a).x);
  end
  initial begin
    #1 b.x = 3;
    #1 a.x = 2;
    #1 i = 1;
    #1 a.x = 4;
    #1 b.x = 5;
    #1 $display("calls %0d", calls);
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: at 3 values 3 3
// CHECK-NEXT: calls 1
