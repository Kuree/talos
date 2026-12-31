// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A function can both dereference a handle and read it as a value.
// The two uses are independent, also through a second call (9.2.2.2.1).
class C;
  static int n;
  int x;
  function int get(int d); return x+d; endfunction
endclass
module top;
  C a=new, b=new, p=a;
  int d,i,s,t,u,v,w,ns,nt,nu,nv,nw;
  function automatic int member(); return p.x; endfunction
  function automatic int nested(); return member()+d; endfunction
  function automatic int value(); return p==null ? -1 : member(); endfunction
  class R;
    rand int x;
    constraint limit { x>=i; }
  endclass
  R r=new;
  always_comb begin s=nested(); ns++; end
  always_comb begin t=value(); nt++; end
  always_comb begin u=p.n; nu++; end
  always_comb begin v=r.randomize() with { x==local::d; }; nv++; end
  initial #0 forever @* begin w=p.get(d); nw++; end
  task automatic show();
    #1 $display("%0d/%0d %0d/%0d %0d/%0d %0d/%0d %0d/%0d",
                s,ns,t,nt,u,nu,v,nv,w,nw);
  endtask
  initial begin
    show();
    a.x=3; b.x=4; i=-1; show();
    p=b; show();
    d=5; show();
    C::n=7; show();
    $finish(0);
  end
endmodule
// CHECK: 0/1 0/1 0/1 1/1 0/0
// CHECK-NEXT: 0/1 0/1 0/1 1/1 0/0
// CHECK-NEXT: 0/1 4/2 0/1 1/1 4/1
// CHECK-NEXT: 9/2 4/2 0/1 1/2 9/2
// CHECK-NEXT: 9/2 4/2 7/2 1/2 9/2
