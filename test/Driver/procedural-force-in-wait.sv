// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The wait and the force in its condition each follow the field that
// their function read (4.9.2, 9.4.3).
class Box;
  int v;
endclass
module top;
  Box a,b;
  int z;
  function automatic int inner();
    return b.v;
  endfunction
  function automatic int outer();
    int t;
    t = a.v;
    force z = inner();
    return t;
  endfunction
  initial begin
    a = new;
    b = new;
    wait (outer() == 2);
    $display("ready %0d %0d", $time, z);
  end
  initial begin
    #1 a.v = 1;
    #1 b.v = 8;
    #1 a.v = 2;
    #1 b.v = 9;
    #1 $display("later %0d", z);
  end
endmodule
// CHECK: ready 3 8
// CHECK-NEXT: later 9
