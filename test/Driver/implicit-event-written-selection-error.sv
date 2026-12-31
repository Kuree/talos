// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The list variable is known before traversal (9.4.2.2).
class item;
  int f;
  item next;
endclass

module top;
  item list, head=new, tail_node=new;
  int total;
  always @* begin
    total = 0;
    for (item i = list; i != null; i = i.next) total += i.f;
    $display("sum %0d at %0d",total,$time);
  end
  initial begin
    head.f=2;
    tail_node.f=3;
    head.next=tail_node;
    #1 list=head;
    #1 tail_node.f=7;
    #1 list=tail_node;
    #1 $display("done");
    $finish(0);
  end
endmodule
// CHECK: sum 5 at 1
// CHECK-NEXT: sum 7 at 3
// CHECK-NEXT: done
