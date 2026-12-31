// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// Rebinding source samples the new queue. Queue changes alone are silent.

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
    // CHECK: 0 0
    #1 $display("%0d %0d", size, element);
    second.queue.push_back(2);
    // CHECK-NEXT: 0 0
    #1 $display("%0d %0d", size, element);
    first.queue[0] = 3;
    // CHECK-NEXT: 0 0
    #1 $display("%0d %0d", size, element);
    source = second;
    // CHECK-NEXT: 1 2
    #1 $display("%0d %0d", size, element);
    second.queue = '{4, 5};
    // CHECK-NEXT: 1 2
    #1 $display("%0d %0d", size, element);
    $finish(0);
  end
endmodule
