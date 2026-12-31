// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Follow the receiver through a value argument and an array element.
// The method runs once, and the wait uses the new handle (4.9.2, 10.6).
class Box;
  int x;
  virtual function int get();
    return x;
  endfunction
endclass

module top;
  Box a, b, h[2];
  int d, calls;
  function automatic int read(Box obj);
    calls++;
    return obj.get();
  endfunction
  function automatic int move();
    int v = read(h[1]);
    h[1] = b;
    return v;
  endfunction

  initial begin
    a = new;
    b = new;
    h[1] = a;
    assign d = move();
    #1 b.x = 2;
    #1 $display("%0d %0d", d, calls);
    a.x = 3;
    #1 $display("%0d %0d", d, calls);
    b.x = 4;
    #1 $display("%0d %0d", d, calls);
    deassign d;
    b.x = 5;
    #1 $display("%0d %0d", d, calls);
    // CHECK: 2 2
    // CHECK-NEXT: 2 2
    // CHECK-NEXT: 4 3
    // CHECK-NEXT: 4 3
  end
endmodule
