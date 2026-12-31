// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s --check-prefix=CHECK --check-prefix=TWO

// 6.16.2, 6.16.3, 6.16.8, 11.5.1. Without --two-state, an invalid string index
// reads 0 and writes nothing across brackets, getc, putc, and substr,
// including wide (>64, >128 bit) and call indices.
module top;
  typedef struct packed { logic [64:0] hi; bit lo; } S;
  typedef union packed { logic [128:0] a, b; } U;

  function automatic logic [3:0] ix4();
    $write("4");
    return 4'b0z01;
  endfunction
  function automatic logic [131:0] ix132();
    $write("W");
    return {100'd1, 28'd0, 4'b0z01};
  endfunction

  string s = "AB";
  int q[$] = '{5, 6};
  logic [3:0] v4 = 4'b0x01;
  logic [131:0] v132 = {100'd1, 28'd0, 4'b0z01};
  S vs = '{65'bx, 1'b1};
  U vu = {97'd1, 28'd0, 4'b0z01};

  initial begin
    // Literal invalid indices stay invalid in both modes.
    $display("lit %0d %0d [%s] [%s]", s[4'b0x01], s.getc(4'b0z01),
             s.substr(4'b0x01, 1), s.substr(0, 132'hz));
    s[4'b0x01] = "X";
    s.putc(4'b0z01, "Y");
    s[4'b0x01] <= "Z";
    #1 $display("litafter %s", s);

    // Explicit int' cast clears X/Z before indexing in both modes.
    $display("cast %0d %0d", s[int'(4'b0z01)], s.getc(int'(4'b0z01)));

    // Runtime variables and calls: invalid in 4-state, projected in --two-state.
    $display("var %0d %0d %0d %0d %0d", s[v4], s.getc(v4), s[v132], s.getc(vs),
             s.getc(vu));
    $display("call %0d %0d %0d %0d", s[ix4()], s.getc(ix4()), s[ix132()],
             s.getc(ix132()));
    s[ix4()] = "X";
    s.putc(ix4(), "Y");
    s.putc(ix132(), "Z");
    q.delete(ix132());
    q.insert(ix132(), 9);
    $display("after %s %p", s, q);
  end
endmodule
// CHECK: lit 0 0 [] []
// CHECK-NEXT: litafter AB
// CHECK-NEXT: cast 66 66
// FOUR-NEXT: var 0 0 0 0 0
// FOUR-NEXT: 44WWcall 0 0 0 0
// FOUR-NEXT: 44WWWafter AB '{5, 6}
// TWO-NEXT: var 66 66 66 66 66
// TWO-NEXT: 44WWcall 66 66 66 66
// TWO-NEXT: 44WWWafter AZ '{5, 9}
