// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The ref binds once. Moving a queue element or rebinding the caller's
// variable does not change the value of the formal (13.5.2, 7.10.3).
class C; int x; endclass
module top;
  C a=new, b=new, p=a;
  int q[$]='{1,2};
  int i,z,d,star,comb,outer,inner,runs;
  task automatic listen(ref int r);
    forever @* $display("ref %0d %0d",$time,r);
  endtask
  initial listen(p.x);
  initial listen(q[1]);
  initial #0 forever @* assert(d>=0) star=i;
  always_comb assert(d>=0) comb=i;
  initial #0 forever @* begin
    outer+=(d>=0);
    @(i) inner=z;
  end
  initial #0 forever @* begin
    $display("nba %0d %0d",$time,d);
    if (d==1) d<=2;
  end
  initial #0 forever @* begin
    runs++;
    if (runs<6) b.x<=b.x+d;
  end
  initial begin
    #1 p=b; q.push_front(9); i=1;
    #1 $display("actions %0d %0d",star,comb);
    q[2]=4; b.x=3; z=3;
    #1 a.x=7; q.delete(2);
    #1 q.push_back(7); i=2;
    #1 d=1;
    #1 $display("actions %0d %0d nested %0d %0d feedback %0d %0d",
                star,comb,outer,inner,runs,b.x);
    $finish(0);
  end
endmodule

// CHECK-NOT: ref
// CHECK: actions 1 0
// CHECK-NEXT: ref 2 4
// CHECK-NEXT: ref 3 7
// CHECK-NEXT: nba 5 1
// CHECK-NEXT: nba 5 2
// CHECK-NEXT: actions 2 2 nested 2 3 feedback 2 6
