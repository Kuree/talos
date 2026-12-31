// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// An empty delete changes nothing. A key expression can write another
// container without changing the array being indexed (9.4.2, 9.4.2.2).
module top;
  int m[int], q[$], logq[$];
  function automatic int key();
    logq.push_back(2);
    return 9;
  endfunction
  initial #0 forever @* $display("at %0d size %0d", $time, m.num() + q.size());
  initial begin
    #1 q.delete();
    #1 m.delete();
    #1 m[1] = 2;
    #1 m.delete(key());
    #1 m.delete(1);
    #1 $display("calls %0d", logq.size());
    $finish;
  end
endmodule
// CHECK-NOT: at
// CHECK: at 3 size 1
// CHECK-NEXT: at 5 size 0
// CHECK-NEXT: calls 1
