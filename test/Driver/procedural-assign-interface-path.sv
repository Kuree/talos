// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

interface bus;
  int x;
  int q[$] = '{0};
endinterface
module top;
  bus a(), b(), other();
  virtual bus bank[2];
  int k, n, d, y;
  function automatic int index_of();
    n++;
    return k;
  endfunction
  function automatic int read();
    return bank[index_of()].q[0];
  endfunction
  function automatic int change(virtual bus v);
    v = b;
    return v.x;
  endfunction
  initial begin
    bank[0] = a;
    bank[1] = b;
    assign d = read();
    force y = change(bank[0]);
    #1 other.q[0] = 7;
    #1 $display("%0d %0d", d, n);
    a.q[0] = 4;
    b.x = 9;
    #1 $display("%0d %0d %0d", d, n, y);
    k = 1;
    #1 b.q[0] = 5;
    #1 $display("%0d %0d", d, n);
    // CHECK: 0 1
    // CHECK-NEXT: 4 2 9
    // CHECK-NEXT: 5 4
  end
endmodule
