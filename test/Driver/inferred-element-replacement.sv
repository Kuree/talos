// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A constant prefix keeps observing the same index across a replacement.
// Replacing an array while preserving that value does not run the block.
module top;
  int q[$]='{1,2},m[int]='{0:1};
  int calls,reads,entries,a,b,c;
  function automatic int head(); return q[0]; endfunction
  function automatic int nested(); return head(); endfunction
  always_comb begin a=nested(); calls++; end
  always_comb begin b=q[0]; reads++; end
  always_comb begin c=m[0]; entries++; end
  task automatic show();
    #1 $display("%0d/%0d %0d/%0d %0d/%0d",a,calls,b,reads,c,entries);
  endtask
  initial begin
    show();
    q[1]=3; m[1]=5; show();
    q='{1,4}; m='{0:1,1:7}; show();
    q[0]=3; m[0]=4; show();
    q.push_front(9); m[1]=0; show();
    $finish(0);
  end
endmodule
// CHECK: 1/1 1/1 1/1
// CHECK-NEXT: 1/1 1/1 1/1
// CHECK-NEXT: 1/1 1/1 1/1
// CHECK-NEXT: 3/2 3/2 4/2
// CHECK-NEXT: 9/3 9/3 4/2
