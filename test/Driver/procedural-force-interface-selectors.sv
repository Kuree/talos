// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Both occurrences of x name a variable in the instance selected by
// their own receiver, even after the index changes (10.6.2, 25.9).
interface bus;
  int x;
endinterface

module top;
  bus a(), b(), c();
  virtual bus v, bank[3];
  int k, d, calls;
  function automatic int sum(int i);
    calls++;
    return v.x + bank[i+1].x;
  endfunction
  initial begin
    v = a;
    bank[1] = b;
    bank[2] = c;
    force d = sum(k);
    #1 b.x = 2;
    #1 $display("%0d %0d", d, calls);
    k = 1;
    #1 b.x = 3;
    #1 $display("%0d %0d", d, calls);
    c.x = 5;
    #1 $display("%0d %0d", d, calls);
    bank[2] = b;
    #1 $display("%0d %0d", d, calls);
    // CHECK: 2 2
    // CHECK-NEXT: 0 3
    // CHECK-NEXT: 5 4
    // CHECK-NEXT: 3 5
  end
endmodule
