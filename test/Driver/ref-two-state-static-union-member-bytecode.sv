// RUN: talos %s -O0 --execution-tier=bytecode -o %t && %t | FileCheck %s

// IEEE 1800-2023 6.11.2, 13.5.2: a ref to a 2-state member of a union with
// 4-state members reads the X and Z bits another member left there as zeros,
// and a write through it stores known bits. For a union in a variable, a read
// gave their raw value bits and a write left the X or Z in place.

typedef union {
  logic [95:0] w;
  int i[3];
  byte b;
} un_t;

module top;
  un_t s;

  function automatic void show(ref int r);
    $display("read %h", r);
  endfunction

  function automatic void set(ref int r, input int value);
    r = value;
  endfunction

  task automatic bump(ref byte r);
    #1 r++;
  endtask

  task automatic local_union;
    un_t u;
    u.w = 'z;
    show(u.i[1]);
    set(u.i[1], 5);
    $display("local %h", u.w);
  endtask

  // A value that only loses its X and Z bits is a change.
  initial @(s.w) $display("changed %h", s.w);

  initial begin
    #1 s.w[63:32] = 32'h12zx_5z7x;
    show(s.i[1]);
    #1 set(s.i[1], s.i[1]);
    $display("static %h", s.w);
    bump(s.b);
    $display("byte %h", s.w);
    local_union;
  end
endmodule

// CHECK: read 12005070
// CHECK: changed xxxxxxxx12zx5z7xxxxxxxxx
// CHECK: static xxxxxxxx12005070xxxxxxxx
// CHECK-NEXT: byte xxxxxxxx12005070xxxxxx01
// CHECK-NEXT: read 00000000
// CHECK-NEXT: local zzzzzzzz00000005zzzzzzzz
