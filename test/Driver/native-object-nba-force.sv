// RUN: talos -O3 --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 10.6.1, 10.6.2: while a force or a procedural continuous
// assignment holds a class handle, an NBA to it changes nothing, and after
// the release the handle keeps the held object until the next assignment.
module native_object_nba_force;
  class C;
    int x;
    function new(int y);
      x = y;
    endfunction
  endclass
  C c, d, a, b;
  initial begin
    a = new(1);
    b = new(2);
    force c = a;
    assign d = a;
    #1 c <= b;
    d <= b;
    #1 $display("held c=%0d d=%0d", c.x, d.x);
    release c;
    deassign d;
    #1 $display("released c=%0d d=%0d", c.x, d.x);
    c <= b;
    d <= b;
    #1 $display("assigned c=%0d d=%0d", c.x, d.x);
    $finish;
  end
endmodule

// CHECK: held c=1 d=1
// CHECK: released c=1 d=1
// CHECK: assigned c=2 d=2
