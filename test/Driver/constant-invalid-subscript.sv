// RUN: talos --two-state %s -o %t && %t | FileCheck %s

// 6.3.1, 6.11.2, 6.16.2, 6.16.3, 6.16.8, 7.4.5, 7.10.1, 7.10.2.2, 7.10.2.3,
// 11.5.1. Under --two-state, a literal index with X or Z stays invalid across
// brackets, slices, and methods, while a call returns a 2-state value.
module top;
  bit [1:0] p = 2'b11;
  int a[1] = '{1}, d[] = '{1}, q[$] = '{1, 2};
  string s = "AB";
  function automatic logic [3:0] ix();
    $write("I");
    return 4'b0x01;
  endfunction
  initial begin
    $display("%b %0d %0d %0d", p[4'b0x01], a[1'bz], d[1'bx], q[4'b0z01]);
    $display("%p %p", q[1'bx:0], q[0:1'bz]);
    $display("%0d %0d [%s] [%s]", s[4'b0x01], s.getc(4'b0z01),
             s.substr(4'b0x01, 1), s.substr(0, 4'b0z01));
    p[4'b0x01] = 0;
    a[1'bz] = 0;
    d[1'bx] = 0;
    q[4'b0z01] = 0;
    q.delete(4'b0x01);
    q.insert(4'b0z01, 9);
    s[4'b0x01] = "X";
    s.putc(4'b0z01, "Y");
    $display("%b %0d %0d %p %s", p, a[0], d[0], q, s);
    $display("%b %0d %0d %0d %p", p[ix()], q[ix()], s[ix()], s.getc(ix()),
             q[0:ix()]);
  end
endmodule
// CHECK: 0 0 0 0
// CHECK-NEXT: '{} '{}
// CHECK-NEXT: 0 0 [] []
// CHECK-NEXT: 11 1 1 '{1, 2} AB
// CHECK-NEXT: IIIII1 2 66 66 '{1, 2}
