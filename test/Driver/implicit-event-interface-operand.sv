// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The increment reads v and runs once when v is set.
class C;
  int q[$] = {1, 2};
endclass
interface bus;
  C h = new;
endinterface
module top;
  bus a(), b();
  virtual bus v;
  int previous;
  initial #0 forever @* if (v != null) previous = v.h.q[0]++;
  initial begin
    #1 v = a;
    #1 b.h.q[0] = 8;
    #1 a.h.q[1] = 9;
    #1 $display("previous %0d now %0d", previous, a.h.q[0]);
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: previous 1 now 2
