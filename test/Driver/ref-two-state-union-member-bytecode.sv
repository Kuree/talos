// RUN: talos %s -O0 --execution-tier=bytecode -o %t && %t | FileCheck %s

// IEEE 1800-2023 6.11.2: reading a 2-state value from 4-state storage turns X
// and Z bits into zeros. A ref to a 2-state member of a class property union
// read a Z, and an X with a one in its value bits, as ones; so did a partial
// nonblocking assignment to one, for the bits it keeps.

typedef union {
  logic [31:0] w;
  int i;
  byte b[4];
} un_t;

class C;
  un_t u;
endclass

module top;
  C c = new;
  int k = 1;

  task automatic show(ref int r);
    $display("ref %h", r);
  endtask

  task automatic show_byte(ref byte r);
    $display("byte %h", r);
  endtask

  initial begin
    c.u.w = 32'h12zx_5z7x;
    show(c.u.i);
    show_byte(c.u.b[k]);
    c.u.i[7:4] <= 9;
    #1 $display("part %h", c.u.i);
  end
endmodule

// CHECK: ref 12005070
// CHECK-NEXT: byte 50
// CHECK-NEXT: part 12005090
