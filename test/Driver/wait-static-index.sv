// RUN: talos %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Another call changes the selected bit without touching d (9.4.2, 9.4.3).
module top;
  bit [1:0] d = 2;
  function bit ix(bit set);
    bit s[2];
    if (set) s[1] = 1;
    return s[1];
  endfunction
  function bit saved(bit set);
    if (set) return 1;
  endfunction
  initial @(posedge d[ix(0)]) $display("edge %0t", $time);
  initial wait (d[saved(0)]) $display("level %0t", $time);
  initial begin
    #1 void'(ix(1));
    #1 void'(saved(1));
    #1 $display("done");
  end
endmodule
// CHECK: edge 1
// CHECK-NEXT: level 2
// CHECK-NEXT: done
