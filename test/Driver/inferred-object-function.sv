// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: always_comb waits for what a function reads to
// find an object, but not for the property x behind the handle.
class C;
  int x;
  function new(int n); x=n; endfunction
endclass
module top;
  C a=new(4), b=new(3), list[2]='{a,b};
  bit pick_b;
  int i, y, z, runs;
  function automatic C pick(); return pick_b ? b : a; endfunction
  function automatic C element(); return list[i]; endfunction
  always_comb begin y=pick().x; runs++; end
  always_comb z=element().x;
  task automatic show(); #1 $display("%0d %0d %0d",y,z,runs); endtask
  initial begin
    show();
    pick_b=1; i=1; show();
    b.x=8; show();
    pick_b=0; i=0; show();
    $finish(0);
  end
endmodule
// CHECK: 4 4 1
// CHECK-NEXT: 3 3 2
// CHECK-NEXT: 3 3 2
// CHECK-NEXT: 4 4 3
