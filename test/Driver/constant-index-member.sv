// RUN: talos %s -o %t && %t | FileCheck %s
// RUN: talos --two-state %s -o %t && %t | FileCheck %s

// Folding a selected field as the index must still evaluate its receiver.
module top;
  typedef struct packed { logic x, y; } S;
  typedef union packed { bit [64:0] x, y; } U;
  typedef struct { bit [128:0] x; } T;
  function automatic S s();
    $write("S");
    return 2'b10;
  endfunction
  function automatic U u();
    $write("U");
    return 1;
  endfunction
  function automatic T t();
    $write("T");
    return '{1};
  endfunction
  bit [1:0] d = 2;
  initial begin
    $display("%b", d[s().x]);
    $display("%b", d[u().x]);
    $display("%b", d[t().x]);
  end
endmodule
// CHECK: S1
// CHECK-NEXT: U1
// CHECK-NEXT: T1
