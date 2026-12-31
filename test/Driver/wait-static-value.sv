// RUN: talos %s -o %t && %t | FileCheck %s

// A named result and a scalar local may both keep a previous value.
module top;
  function bit local_bit(bit set);
    bit s;
    if (set) s = 1;
    return s;
  endfunction
  function bit saved(bit set);
    if (set) saved = 1;
  endfunction
  initial wait (local_bit(0)) $display("level %0t", $time);
  initial @(posedge saved(0)) $display("edge %0t", $time);
  initial begin
    #1 void'(local_bit(1));
    #1 void'(saved(1));
    #1 $display("done");
  end
endmodule
// CHECK: level 1
// CHECK-NEXT: edge 2
// CHECK-NEXT: done
