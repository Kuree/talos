// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The child finishes before the read, even with join_none followed by
// wait fork. Only the newly selected member changes (9.3.2, 9.4.2.2).
interface bus;
  int x;
endinterface
class C;
  int x;
endclass
module top;
  bus a(), b();
  virtual bus v, w;
  C h[2], p, other;
  int i;
  task automatic pick();
    i = 1;
  endtask
  initial #0 forever @* begin
    fork v = b; join
    $display("joined %0d", v.x);
  end
  initial #0 forever @* begin
    fork
      begin fork w = b; join end
    join_any
    $display("nested %0d", w.x);
  end
  initial #0 forever @* begin
    fork pick(); join_none
    wait fork;
    $display("task %0d", h[i].x);
  end
  initial #0 forever @* begin
    fork p = other; join
    $display("object %0d", p.x);
  end
  initial begin
    v = a;
    w = a;
    h[0] = new;
    h[1] = new;
    p = new;
    other = new;
    #1 b.x = 7;
    #1 h[1].x = 8;
    #1 other.x = 9;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK-DAG: joined 7
// CHECK-DAG: nested 7
// CHECK: task 8
// CHECK-NEXT: object 9
// CHECK-NEXT: done
