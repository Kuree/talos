// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// Active nested random objects without their own constraints or hooks still
// belong to the active object set, so constraints through them or through
// aliasing non-rand handles solve their fields (IEEE 1800-2023 18.4, 18.5.8).
module top;
  class M;
    rand bit [3:0] v;
  endclass
  class L;
    rand int v;
    rand M m;
  endclass
  class I;
    rand L l;
  endclass
  class C;
    rand I p, q;
    L alias_l;
    constraint c {
      p.l.v inside {[4:11]};
      if (q != null) q.l.v inside {[8:15]};
      if (alias_l != null) alias_l.v inside {[6:10]};
      if (p.l.m != null) p.l.m.v inside {[3:6]};
    }
  endclass

  C c = new;
  L other = new;
  int r, bad;
  int seen_min = 99, seen_max = -1;

  initial begin
    c.p = new;
    c.p.l = new;
    c.p.l.m = new;
    repeat (64) begin
      r = c.randomize();
      if (r != 1 || !(c.p.l.v inside {[4:11]}) || !(c.p.l.m.v inside {[3:6]}))
        bad++;
      if (c.p.l.v < seen_min) seen_min = c.p.l.v;
      if (c.p.l.v > seen_max) seen_max = c.p.l.v;
    end
    $display("deep bad=%0d span=%0d", bad, seen_min < seen_max);
    // CHECK: deep bad=0 span=1

    // Aliased depth-2 rand handles and a non-rand handle naming that object.
    c.q = new;
    c.q.l = c.p.l;
    c.alias_l = c.p.l;
    bad = 0;
    repeat (32) begin
      r = c.randomize();
      if (r != 1 || !(c.p.l.v inside {[8:10]})) bad++;
    end
    other.v = 2;
    c.alias_l = other;
    $display("alias bad=%0d state_fail=%0d", bad, c.randomize() == 0);
    // CHECK: alias bad=0 state_fail=1
  end
endmodule
