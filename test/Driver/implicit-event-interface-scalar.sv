// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A virtual variable inside an object lies beyond the named handle.
interface bus;
  int t;
endinterface
class C;
  virtual bus v;
  int count;
endclass
module top;
  bus a(), b();
  C c = new;
  function automatic void inc(ref int x);
    x++;
  endfunction
  initial #0 forever @* if (c.v != null) begin
    c.count++;
    inc(c.v.t);
  end
  initial begin
    #1 c.v = a;
    #1 b.t = 5;
    #1 c.v = b;
    #1 a.t = 4;
    #1 b.t = 7;
    #1 $display("calls %0d result %0d", c.count, b.t);
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: calls 0 result 7
