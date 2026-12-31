// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The enclosing wait ignores fields and signals read after a fork.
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
// CHECK-NOT: {{.}}
// CHECK: done
