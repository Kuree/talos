// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2.2, 11.4.2, 25.9. An increment used as an
// operand reads the selected property, including its other elements.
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
// CHECK: previous 2 now 3
