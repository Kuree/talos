// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 4.9.7, 10.9, 13.5, 25.5.4: a subroutine argument can be the
// element of an assignment pattern in a modport that a variable index names.
// The copy on return writes the operand that the index names then, and none if
// there is no such element.
interface I;
  typedef logic [7:0] T[2];
  logic [7:0] a = 0, b = 0;
  modport o(output .q(T'{a, b}));
  modport io(inout .q(T'{a, b}));
endinterface

module sub(I.o x, I.io y);
  int i = 1;
  task set(output logic [7:0] value);
    value = 1;
  endtask
  task late(output logic [7:0] value);
    i = 0;
    value = 8'h55;
  endtask
  task add(inout logic [7:0] value);
    value += 3;
  endtask
  initial begin
    set(x.q[i]);
    // CHECK: set 00 01
    $display("set %h %h", top.x.a, top.x.b);
    late(x.q[i]);
    // CHECK-NEXT: late 55 01
    $display("late %h %h", top.x.a, top.x.b);
    add(y.q[i]);
    i = 1;
    add(y.q[i]);
    // CHECK-NEXT: add 58 04
    $display("add %h %h", top.x.a, top.x.b);
    i = 5;
    set(x.q[i]);
    // CHECK-NEXT: none 58 04
    $display("none %h %h", top.x.a, top.x.b);
  end
endmodule

module top;
  I x();
  sub s(x, x);
endmodule
