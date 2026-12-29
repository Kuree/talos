// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --vpi=full %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// IEEE 1800-2023 18.5.11 orders the packed random variable (6.4, 7.4.1)
// passed as a constraint function argument together with constraints holding
// only variables of that priority, without pulling lower-priority constraints
// or merging separate stages of a chain within one packed struct.
module top;
  typedef struct packed { bit [7:0] a, b, c; } H;

  class BitSelect;
    rand bit signed [7:0] v;
    rand int k;
    int n;
    function int f(bit b);
      return b ? 7 : 9;
    endfunction
    constraint c { v inside {-3, -4}; k == f(v[n]); }
  endclass

  class Uniformity;
    rand bit [7:0] v;
    rand int k;
    function int f(bit b);
      return b ? 1 : 2;
    endfunction
    constraint c { v inside {1, 3, 5, 7, 9, 20}; k == f(v[0]); }
  endclass

  class NoEdge;
    rand bit signed [7:0] v;
    int n;
    function bit f(bit b);
      return b;
    endfunction
    constraint c { v inside {-3, -4}; f(v[n]) == 1; }
  endclass

  class PackedChain;
    rand H h;
    rand bit [7:0] m;
    function bit [7:0] f(bit [7:0] x);
      return x + 8'd1;
    endfunction
    constraint c { h.b == f(h.a); m == f(h.b); h.c == 8'd5; }
  endclass

  class PackedChainCoupled;
    rand H h;
    rand bit [7:0] m;
    function bit [7:0] f(bit [7:0] x);
      return x + 8'd1;
    endfunction
    constraint c { h.b == f(h.a); m == f(h.b); h.a + h.c == 8'd10; h.c < 8'd5; }
  endclass

  class FrameFields;
    rand H h;
    rand bit [7:0] n;
    function bit [7:0] f(bit [7:0] x);
      return x * 8'd3;
    endfunction
    constraint c { h.a == f(h.c); h.b == n; n inside {[4:20]}; }
  endclass

  class SumWithOther;
    rand bit [7:0] v, w;
    rand int k;
    bit on;
    function int f(bit b);
      return b;
    endfunction
    constraint c {
      if (on) v inside {8'd55, 8'd65};
      k == f(v[0]);
      v + w == 8'd100;
      w < 8'd50;
    }
  endclass

  class Box;
    rand bit signed [7:0] v;
  endclass

  class AliasedSlice;
    rand Box p, q;
    rand int k;
    int n;
    function int f(bit b);
      return b ? 7 : 9;
    endfunction
    constraint c { p.v inside {-3, -4}; k == f(q.v[n]); }
  endclass

  BitSelect bs = new;
  Uniformity un = new;
  NoEdge ne = new;
  PackedChain pc = new;
  PackedChainCoupled pcc = new;
  FrameFields ff = new;
  SumWithOther sw = new;
  AliasedSlice al = new;

  int bad, failed, seen20;
  initial begin
    repeat (64) begin
      bs.n = (bs.n + 1) % 8;
      if (!bs.randomize() || !(bs.v inside {-3, -4}) || bs.k != bs.f(bs.v[bs.n]))
        bad++;
    end
    bs.n = 0;
    repeat (64)
      if (!bs.randomize() with { k == 7; }) failed++;
      else if (bs.v != -3 || bs.k != 7) bad++;

    repeat (240) begin
      if (!un.randomize() || !(un.v inside {1, 3, 5, 7, 9, 20}) ||
          un.k != un.f(un.v[0]))
        bad++;
      if (un.v == 20)
        seen20++;
    end

    ne.n = 1;
    repeat (8)
      if (ne.randomize()) bad++;
    for (int i = 2; i < 8; i++) begin
      ne.n = i;
      repeat (8)
        if (!ne.randomize() || !(ne.v inside {-3, -4})) bad++;
    end

    repeat (32) begin
      if (!pc.randomize() || pc.h.b != pc.f(pc.h.a) || pc.m != pc.f(pc.h.b) ||
          pc.h.c != 8'd5)
        bad++;
      if (!pcc.randomize() || pcc.h.b != pcc.f(pcc.h.a) ||
          pcc.m != pcc.f(pcc.h.b) || 8'(pcc.h.a + pcc.h.c) != 8'd10 ||
          pcc.h.c >= 8'd5)
        bad++;
      if (!ff.randomize() || ff.h.a != ff.f(ff.h.c) || ff.h.b != ff.n ||
          !(ff.n inside {[4:20]}))
        bad++;
    end

    for (int on = 0; on <= 1; on++) begin
      sw.on = on;
      repeat (64)
        if (!sw.randomize() || sw.k != sw.f(sw.v[0]) ||
            8'(sw.v + sw.w) != 8'd100 || sw.w >= 8'd50 ||
            (on && !(sw.v inside {8'd55, 8'd65})))
          bad++;
    end

    al.p = new;
    al.q = al.p;
    repeat (32) begin
      al.n = (al.n + 1) % 8;
      if (!al.randomize() || !(al.p.v inside {-3, -4}) ||
          al.q.v != al.p.v || al.k != al.f(al.q.v[al.n]))
        bad++;
    end
    al.q = new;
    repeat (32) begin
      al.n = (al.n + 1) % 8;
      if (!al.randomize() || !(al.p.v inside {-3, -4}) ||
          al.k != al.f(al.q.v[al.n]))
        bad++;
    end

    $display("bad=%0d both=%0d uniform=%0d",
             bad, failed > 0 && failed < 64, seen20 >= 15 && seen20 <= 70);
    // CHECK: bad=0 both=1 uniform=1
  end
endmodule
