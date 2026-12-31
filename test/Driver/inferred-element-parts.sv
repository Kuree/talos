// RUN: talos -O3 %s -o %t && %t | FileCheck %s --implicit-check-not="{{^[1-9]}}"
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s --implicit-check-not="{{^[1-9]}}"
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s --implicit-check-not="{{^[1-9]}}"

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: the longest static prefix goes on behind
// the constant index or key of a queue, dynamic or associative array. Another
// element, another part of the element and a whole assignment that leaves the
// part equal wake nobody.
module top;
  typedef struct packed {logic [7:0] hi, lo;} P;
  typedef struct {int other; int q[$];} R;
  typedef union packed {bit b; logic l;} U;
  P q[$]='{16'h0102, 16'h0304};
  int d[], m[int], n[string], rows[][2];
  R r;
  U u[$]='{1'b0};
  function automatic int low(); return q[0][3:0]; endfunction
  function automatic int one(int k); return k; endfunction
  always_comb $display("%0d q.lo %0d",$time,q[0].lo);
  always_comb $display("%0d low() %0d",$time,low());
  always_comb $display("%0d d %0d",$time,d[1]);
  always_comb $display("%0d m %0d",$time,m[-2]);
  always_comb $display("%0d n %0d",$time,n["red"]);
  always_comb $display("%0d rows %0d",$time,rows[0][1]);
  always_comb $display("%0d r.q %0d",$time,r.q[0]);
  always_comb $display("%0d u %0d",$time,u[0].b);
  always_comb $display("%0d call %0h",$time,q[one(1)]);
  initial begin
    #1;
    // No change of a watched part.
    q[0].hi=9; d=new[2]; d[0]=1; m[2]=4; n["tan"]=5; rows=new[2]; r.other=1;
    r.q.push_back(0); u[0].l=1'bx; rows[0][0]=3; q[0].lo=8'h12;
    #1 $display("--");
    q[0].lo=8'h13; d[1]=6; m[-2]=7; n["red"]=8; rows[0][1]=9; u[0].l=1;
    r.q.push_front(4);
    #1 $display("--");
    q='{16'h0013, 16'h0005}; d='{4,6}; m='{-2:7}; n='{"red":8};
    #1 $display("--");
    q[1]=0; d='{6}; m.delete(-2); n.delete("red"); rows.delete(); r.q.delete();
    #1 $finish(0);
  end
endmodule
// CHECK: {{^}}1 q.lo 18{{$}}
// CHECK: {{^}}--
// CHECK-DAG: {{^}}2 q.lo 19{{$}}
// CHECK-DAG: {{^}}2 low() 3{{$}}
// CHECK-DAG: {{^}}2 d 6{{$}}
// CHECK-DAG: {{^}}2 m 7{{$}}
// CHECK-DAG: {{^}}2 n 8{{$}}
// CHECK-DAG: {{^}}2 rows 9{{$}}
// CHECK-DAG: {{^}}2 r.q 4{{$}}
// CHECK-DAG: {{^}}2 u 1{{$}}
// CHECK: {{^}}--
// CHECK: {{^}}3 call 5{{$}}
// CHECK: {{^}}--
// CHECK-DAG: {{^}}4 d 0{{$}}
// CHECK-DAG: {{^}}4 m 0{{$}}
// CHECK-DAG: {{^}}4 n 0{{$}}
// CHECK-DAG: {{^}}4 rows 0{{$}}
// CHECK-DAG: {{^}}4 r.q 0{{$}}
// CHECK-DAG: {{^}}4 call 0{{$}}
