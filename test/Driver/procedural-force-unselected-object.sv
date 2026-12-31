// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Binding an untaken arm must tolerate null handles. Each new handle
// and the queue it leads to are inputs of the force (4.9.2, 10.6.2).
class Box;
  Box link;
  int q[$];
endclass
module top;
  Box a;
  int d;
  bit sel;
  function automatic int read();
    return (sel ? a.link.q[0] : 1) + int'($time);
  endfunction
  initial begin
    force d = read();
    #1 $display("%0d", d);
    a = new;
    #1 $display("%0d", d);
    a.link = new;
    #1 $display("%0d", d);
    a.link.q.push_back(5);
    #1 $display("%0d", d);
    // CHECK: 1
    // CHECK-NEXT: 2
    // CHECK-NEXT: 3
    // CHECK-NEXT: 4
  end
endmodule
