// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

class C; int x; endclass
module top;
  typedef struct { C c; int tag; } R;
  C p=new, b=new, h[2], q[$];
  R r;
  int d,i,j,value,visits,other,updates,z;
  bit [1:0] t;
  int n,old,op;
  initial #0 forever @* begin
    i=1;
    value=h[i].x+d;
    i=0;
    visits++;
  end
  initial #0 forever @* begin
    z=r.c.x+q[0].x;
    other++;
  end
  always_comb begin
    // A class receiver alone adds nothing. Its index still counts.
    op=h[j].x+r.c.x+q[0].x;
  end
  initial #0 forever @* begin
    n++;
    updates+=d;
    t[j]=1;
  end
  initial #0 forever @* old=n++;
  task automatic show();
    #1 $display("%0d/%0d %0d/%0d %0d",value,visits,z,other,op);
  endtask
  initial begin
    h[0]=p; h[1]=b; r.c=p; q={p};
    #1 b.x=7; show();
    d=1; show();
    p.x=2; show();
    h[0]=b; r.tag=1; show();
    q.push_back(b); show();
    q[0]=b; show();
    n=8;
    #1 j=1; show();
    $display("updates %0d old %0d",updates,old);
    $finish(0);
  end
endmodule

// CHECK: 0/0 0/0 0
// CHECK-NEXT: 8/1 0/0 0
// CHECK-NEXT: 8/1 0/0 0
// CHECK-NEXT: 8/2 4/1 0
// CHECK-NEXT: 8/2 4/2 0
// CHECK-NEXT: 8/2 9/3 0
// CHECK-NEXT: 8/2 9/3 16
// CHECK-NEXT: updates 2 old 10
