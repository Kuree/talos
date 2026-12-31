// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The parent waits for the virtual handle read in the child.
interface bus;
  int q[$] = {0, 0};
endinterface
module top;
  bus a(), b();
  virtual bus v;
  function automatic void put(output int x);
    x = 8;
  endfunction
  initial #0 forever @* begin
    if (v != null) fork put(v.q[0]); join
    $display("event %0d", $time);
  end
  initial begin
    #1 a.q[0] = 1;
    #1 v = b;
    #1 a.q[1] = 3;
    #1 b.q[1] = 4;
    #1 v = null;
    #1 b.q[0] = 6;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: event 2
// CHECK-NEXT: event 5
// CHECK-NEXT: done
