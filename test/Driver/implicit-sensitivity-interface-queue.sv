// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// always_comb waits for the queue of the interface instance that a virtual
// interface held when the process read it (IEEE 1800-2023 9.2.2.2.1, 25.9),
// also where the process assigns the virtual interface.

interface bus;
  int queue[$];
endinterface

module top;
  bus first(), second();
  virtual bus source = first, own;
  int size, element;
  always_comb size = source.queue.size();
  always_comb begin
    own = source;
    element = own.queue.size() == 0 ? 0 : own.queue[0];
    own = null;
  end
  initial begin
    #1 first.queue.push_back(1);
    // CHECK: 1 1
    #1 $display("%0d %0d", size, element);
    second.queue.push_back(2);
    // CHECK-NEXT: 1 1
    #1 $display("%0d %0d", size, element);
    first.queue[0] = 3;
    // CHECK-NEXT: 1 3
    #1 $display("%0d %0d", size, element);
    source = second;
    // CHECK-NEXT: 1 2
    #1 $display("%0d %0d", size, element);
    second.queue = '{4, 5};
    // CHECK-NEXT: 2 4
    #1 $display("%0d %0d", size, element);
    $finish(0);
  end
endmodule
