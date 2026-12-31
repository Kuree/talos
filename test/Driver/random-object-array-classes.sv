// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: not --status=19 %t/native 2> %t/errors | FileCheck %s
// RUN: FileCheck %s --check-prefix=ERROR < %t/errors

// The elements of an array of rand handles are randomized with the constraints
// of their own classes, a guard excludes the elements that are null, and a
// state variable may select an element (IEEE 1800-2023 18.4, 18.5.8, 18.5.12).
module top;
  class Item;
    rand bit [3:0] v;
    constraint k { v > 2; }
  endclass
  class Small extends Item;
    rand bit [3:0] w;
    constraint s { v < 5; w == v + 1; }
  endclass
  class Mixed;
    rand Item m[3];
    rand bit [5:0] total;
    constraint c {
      foreach (m[i]) m[i] != null -> total > m[i].v;
      m[2] == null -> total == 40;
      m[0].v != m[1].v;
    }
  endclass
  class Select;
    rand Item m[3:1];
    rand bit [3:0] picked;
    logic signed [3:0] k;
    constraint c { m[k].v == picked; m[1].v == 4; m[2].v == 5; m[3].v == 6; }
  endclass
  Mixed mixed = new;
  Select select = new;
  Small little[3];
  int bad;
  initial begin
    // CHECK: null 0
    $display("null %0d", mixed.randomize());
    for (int kinds = 0; kinds < 8; ++kinds) begin
      foreach (mixed.m[i])
        if (kinds[i]) begin
          little[i] = new;
          mixed.m[i] = little[i];
        end else
          mixed.m[i] = new;
      if (!mixed.randomize()) ++bad;
      foreach (mixed.m[i]) begin
        if (mixed.m[i].v <= 2 || mixed.total <= mixed.m[i].v) ++bad;
        if (kinds[i] && (little[i].v >= 5 || little[i].w != little[i].v + 1))
          ++bad;
      end
      if (mixed.m[0].v == mixed.m[1].v) ++bad;
    end
    // CHECK-NEXT: classes 0
    $display("classes %0d", bad);
    mixed.m[2] = null;
    // CHECK-NEXT: guard 1 40
    $write("guard %0d ", mixed.randomize());
    $display("%0d", mixed.total);
    foreach (select.m[i]) select.m[i] = new;
    // CHECK-NEXT: 0:0 1:1 4 2:1 5 3:1 6 4:0 x:0 -1:0
    for (int i = 0; i < 5; ++i) begin
      select.k = i;
      $write("%0d:%0d ", i, select.randomize());
      if (i inside {[1:3]}) $write("%0d ", select.picked);
    end
    // ERROR: random-object-array-classes.sv:31:20: error: constraint state contains X or Z
    // ERROR-NOT: error:
    select.k = 'x;
    $write("x:%0d ", select.randomize());
    select.k = -1;
    $display("-1:%0d", select.randomize());
  end
endmodule
