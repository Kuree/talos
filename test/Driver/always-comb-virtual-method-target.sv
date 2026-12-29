// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 25.9. The function reads the virtual interface
// to find the object. Replacing just the class handle does not run the block.
class Box;
  int q[$];
endclass
interface Bus;
  Box obj = new;
endinterface

module top;
  Bus first(), second();
  virtual Bus sel;
  bit ready;

  function automatic void put();
    sel.obj.q.push_back(1);
  endfunction
  always_comb if (ready) put();

  initial begin
    #1 sel = first;
    #1 ready = 1;
    #1 sel = second;
    #1 $display("sizes %0d %0d", first.obj.q.size(), second.obj.q.size());
    second.obj = first.obj;
    #1 $display("first %0d", first.obj.q.size());
    $finish;
  end
  // CHECK: sizes 1 1
  // CHECK-NEXT: first 1
endmodule
