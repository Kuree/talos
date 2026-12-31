// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The function reads the contents of the queue selected by v (4.9.2).
interface bus;
  int q[$];
endinterface

module top;
  bus a(), b();
  virtual bus v;
  int d, calls;
  function automatic int get();
    calls++;
    return v.q[0];
  endfunction

  initial begin
    a.q = '{2};
    b.q = '{7};
    v = a;
    assign d = get();
    #1 v = b;
    #1 $display("switch %0d %0d", d, calls);
    a.q[0] = 8;
    #1 $display("old %0d %0d", d, calls);
    b.q[0] = 9;
    #1 $display("current %0d %0d", d, calls);
    b.q = '{10};
    #1 $display("replace %0d %0d", d, calls);
    // CHECK: switch 7 2
    // CHECK-NEXT: old 7 2
    // CHECK-NEXT: current 9 3
    // CHECK-NEXT: replace 10 4
  end
endmodule
