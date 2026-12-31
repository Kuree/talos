// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A virtual call excludes instance state while retaining package variables,
// including when another function calls it (9.2.2.2.1, 25.9).
package P;
  int d;
endpackage
interface bus;
  int x;
  bit b;
  wire w=b;
  function int f(); return P::d+x+w; endfunction
endinterface
module top;
  bus a(), other();
  virtual bus v=a;
  int y,z,n,m;
  function int g(); return v.f(); endfunction
  always_comb begin y=v.f(); n++; end
  always_comb begin z=g(); m++; end
  task automatic show();
    #1 $display("%0d/%0d %0d/%0d",y,n,z,m);
  endtask
  initial begin
    #1 a.x=2;
    #1 a.b=1; show();
    P::d=3; show();
    v=other; show();
    other.x=5; show();
    $finish(0);
  end
endmodule
// CHECK: 0/1 0/1
// CHECK-NEXT: 6/2 6/2
// CHECK-NEXT: 3/3 3/3
// CHECK-NEXT: 3/3 3/3
