// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// Each element of a fixed-size array of rand handles is a random object:
// constraints may relate the elements, the same object in two elements has one
// value, null has none, and the hooks run once for each object
// (IEEE 1800-2023 18.4, 18.5.8, 18.6.2).
module top;
  class Item;
    rand bit [3:0] v;
    int id;
    constraint k { v > 2; }
    function new(int id); this.id = id; endfunction
    function void pre_randomize(); $write("pre%0d ", id); endfunction
    function void post_randomize(); $write("post%0d ", id); endfunction
  endclass
  class Pair;
    rand Item m[2];
    constraint c { m[0].v + m[1].v == 9; }
  endclass
  class Order;
    rand Item m[2:5];
    constraint c { foreach (m[i]) if (i > 2) m[i].v > m[i - 1].v; }
  endclass
  class Grid;
    rand Item m[1:0][2];
    constraint c {
      foreach (m[i, j]) m[i][j].v == 4 + 2 * i + j;
      unique { m[0][0].v, m[0][1].v, m[1][0].v };
    }
  endclass
  class Holder;
    rand Pair p[2];
    constraint c { p[0].m[0].v < p[1].m[0].v; }
  endclass
  Pair pair = new;
  Order order = new;
  Grid grid = new;
  Holder holder = new;
  bit [3:0] old;
  initial begin
    foreach (pair.m[i]) pair.m[i] = new(i);
    foreach (order.m[i]) order.m[i] = new(i);
    foreach (grid.m[i, j]) grid.m[i][j] = new(2 * i + j);
    foreach (holder.p[i]) begin
      holder.p[i] = new;
      foreach (holder.p[i].m[j]) holder.p[i].m[j] = new(2 * i + j);
    end
    // CHECK: pre0 pre1 post0 post1 1 9
    $write("%0d ", pair.randomize());
    $display("%0d", pair.m[0].v + pair.m[1].v);
    // CHECK-NEXT: pre2 pre3 pre4 pre5 post2 post3 post4 post5 1 1
    $write("%0d ", order.randomize());
    $display("%0d", order.m[2].v < order.m[3].v && order.m[3].v < order.m[4].v
                    && order.m[4].v < order.m[5].v);
    // CHECK-NEXT: pre2 pre3 pre0 pre1 post2 post3 post0 post1 1 4 5 6 7
    $write("%0d ", grid.randomize());
    $display("%0d %0d %0d %0d", grid.m[0][0].v, grid.m[0][1].v, grid.m[1][0].v,
             grid.m[1][1].v);
    // CHECK-NEXT: pre0 pre1 pre2 pre3 post0 post1 post2 post3 1 1
    $write("%0d ", holder.randomize());
    $display("%0d", holder.p[0].m[0].v + holder.p[0].m[1].v == 9
                    && holder.p[1].m[0].v + holder.p[1].m[1].v == 9
                    && holder.p[0].m[0].v < holder.p[1].m[0].v);
    // One object has one value, whose double is not 9.
    pair.m[1] = pair.m[0];
    old = pair.m[0].v;
    // CHECK-NEXT: pre0 0 1
    $write("%0d ", pair.randomize());
    $display("%0d", pair.m[0].v == old);
    // The constraint reads through null.
    pair.m[1] = null;
    // CHECK-NEXT: pre0 0 1
    $write("%0d ", pair.randomize());
    $display("%0d", pair.m[0].v == old);
    // CHECK-NEXT: pre0 post0 1 12
    pair.c.constraint_mode(0);
    $write("%0d ", pair.randomize() with { m[0].v == 12; });
    $display("%0d", pair.m[0].v);
  end
endmodule
