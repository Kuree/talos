// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A queue and a link on the current instance have fixed storage (8.11).
// A ref to the link also names that storage across calls (13.5.2).
class C;
  int q[$], x;
  C link;
  task watch();
    forever @* $display("task %0d size %0d value %0d",$time,q.size(),this.link.x);
  endtask
endclass
module top;
  C a=new, b=new, c=new;
  task automatic show(ref C r);
    forever @* $display("ref %0d value %0d",$time,r.x);
  endtask
  initial begin
    a.link=b;
    fork
      a.watch();
      show(a.link);
    join_none
    #1 a.q.push_back(2);
    #1 b.x=7;
    #1 c.x=3;
    #1 a.link=c;
    #1 a.q[0]=9;
    #1 $display("done");
    $finish(0);
  end
endmodule

// CHECK: task 1 size 1 value 0
// CHECK-NOT: 2 value
// CHECK-NOT: task 2
// CHECK-DAG: task 4 size 1 value 3
// CHECK-DAG: ref 4 value 3
// CHECK: task 5 size 1 value 3
// CHECK-NEXT: done
