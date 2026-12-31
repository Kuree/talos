// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// IEEE 1800-2023 10.9, 25.5.4: a variable index of an assignment pattern in a
// modport names an operand only at run time. An output argument cannot name
// such an element.
// CHECK: modport-pattern-index-error.sv":[[#@LINE+17]]:{{[0-9]+}}): error: this element of a modport expression can only be written by an assignment, because its index is not constant
// CHECK-NOT: error:

interface I;
  typedef logic [7:0] T[2];
  logic [7:0] a, b;
  modport o(output .q(T'{a, b}));
endinterface

module sub(I.o x);
  int i = 1;
  task set(output logic [7:0] value);
    value = 1;
  endtask
  initial begin
    set(x.q[0]);
    x.q[i] = 2;
    set(x.q[i]);
  end
endmodule

module top;
  I x();
  sub s(x);
endmodule
