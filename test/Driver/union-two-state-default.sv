// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// An unpacked union starts as the default of its first member: 0 if that is
// 2-state, also in the bits that a 4-state member shares with it. Its first X
// is a change (IEEE 1800-2023 7.3, 9.4.2).
typedef union { int i; logic [31:0] w; } U;
typedef union { bit [15:0] i; logic [31:0] w; } H;
typedef union { logic [31:0] w; int i; } L;
class C; U u; endclass
module top;
  U u, a[2];
  H h;
  L l;
  C c = new;
  U q[int];
  task automatic show();
    U local_u;
    $display("%h %h %h", local_u.w, c.u.w, q[3].w);
  endtask
  always @(u.w) $display("change %h", u.w);
  initial begin
    // CHECK: 00000000 00000000 xxxx0000 xxxxxxxx
    $display("%h %h %h %h", u.w, a[1].w, h.w, l.w);
    // CHECK-NEXT: 00000000 00000000 00000000
    show();
    // CHECK-NEXT: change xxxxxxxx
    #1 u.w = 'x;
    #1;
  end
endmodule
