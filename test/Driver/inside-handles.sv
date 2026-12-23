// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// The inside operator and the case statement compare handles and events with ==
// and ===, also with null and with the elements of an array of handles, and also
// in a constraint (IEEE 1800-2023 11.4.13, 12.5, 12.5.4).
module top;
  class H; endclass
  class D extends H; endclass
  class C;
    H h, g, both[2];
    rand H object;
    rand bit [3:0] x, y, z, w;
    function new(); h = new; endfunction
    constraint k {
      x == (h inside {null, h} ? 6 : 9);
      y == (h inside {null, g} ? 6 : 9);
      z == (h inside {both} ? 6 : 9);
      !(object inside {g, null}) -> w == 6;
    }
  endclass
  H h, g, two[2], list[$];
  D d;
  C c = new;
  event e, f;
  chandle p;
  string s;
  initial begin
    h = new; g = new; d = new;
    two[1] = g;
    list.push_back(h);
    $display("%b %b %b %b", h inside {null, h}, g inside {null, h},
             h inside {list}, g inside {list});
    $display("%b %b", e inside {f}, p inside {null});
    case (h) null: s = "null"; g: s = "g"; h: s = "h"; endcase
    $display("%s", s);
    case (g) inside null, h: s = "null or h"; two: s = "two"; endcase
    $display("%s", s);
    $display("%b %b", d inside {h, d}, h inside {d});
    h = d;
    $display("%b %b", d inside {h}, h inside {d});
    if (!c.randomize()) $display("failed");
    $display("%0d %0d %0d", c.x, c.y, c.z);
    c.both[1] = c.h;
    c.object = c.h;
    if (!c.randomize()) $display("failed");
    $display("%0d %0d", c.z, c.w);
  end
endmodule

// CHECK: 1 0 1 0
// CHECK-NEXT: 0 1
// CHECK-NEXT: h
// CHECK-NEXT: two
// CHECK-NEXT: 1 0
// CHECK-NEXT: 1 1
// CHECK-NEXT: 6 9 9
// CHECK-NEXT: 6 6
