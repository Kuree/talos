// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// At the wait the queue and handle already have their new values (10.6).
// Neither the function's own writes nor the old object should wake it.
class Box;
  int x;
endclass
module top;
  Box a, b, h;
  int q[$] = '{1};
  int d, z, calls;
  function automatic int replace();
    int value = q[0] + 1;
    q = '{value};
    return value;
  endfunction
  function automatic int select();
    int value = h.x;
    calls++;
    h = b;
    return value;
  endfunction
  initial begin
    a = new;
    b = new;
    a.x = 10;
    b.x = 11;
    h = a;
    assign d = replace();
    force z = select();
    #1 a.x = 12;
    #1 $display("%0d %0d %0d", d, z, calls);
    q[0] = 5;
    b.x = 20;
    #1 $display("%0d %0d %0d", d, z, calls);
    q[0] = 9;
    b.x = 30;
    #1 $display("%0d %0d %0d", d, z, calls);
    // CHECK: 2 10 1
    // CHECK-NEXT: 6 20 2
    // CHECK-NEXT: 10 30 3
  end
endmodule
