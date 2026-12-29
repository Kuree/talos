// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t --seed=7 | FileCheck %s

module top;
  typedef struct packed { bit a, b, c; } Header;
  class Frame;
    rand Header h;
    rand bit y, w;
    bit chain, forward;
    function bit f(bit x); return x; endfunction
    // The shared c does not join a and b into a cycle. With the chain
    // disabled, b must still be solved with w (18.5.11, 18.9).
    constraint stages {
      if (forward) h.b == f(h.a); else h.a == f(h.b);
      y == f(h.b);
      h.a -> h.c;
      h.b -> h.c;
    }
    constraint fields {
      if (!chain) { y == f(h.a); h.b == w; w == 0; }
    }
  endclass
  Frame p = new;
  int bad;
  initial begin
    p.chain = 1;
    repeat (64) begin
      p.forward = !p.forward;
      if (!p.randomize() || p.h.a != p.h.b || p.y != p.h.b ||
          (p.h.a && !p.h.c)) bad++;
    end
    $display("chain=%0d", bad);
    p.chain = 0;
    p.stages.constraint_mode(0);
    repeat (64)
      if (!p.randomize() || p.h.b || p.w || p.y != p.h.a) bad++;
    $display("fields=%0d", bad);
    // CHECK: chain=0
    // CHECK-NEXT: fields=0
  end
endmodule
