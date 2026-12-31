// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The whole queue is read. Swapping equal elements leaves its value
// unchanged, whereas the store changes it (9.4.2, 11.5.3).
module top;
  int q[$]='{3,3};
  int visits,size;
  always_comb begin size=q.size(); visits++; end
  initial begin
    #1 q.reverse();
    #1 $display("%0d",visits);
    q[0]=4;
    #1 $display("%0d",visits);
    $finish(0);
  end
endmodule
// CHECK: 1
// CHECK-NEXT: 2
