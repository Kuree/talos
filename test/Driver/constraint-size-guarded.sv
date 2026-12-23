// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// An array whose size no constraint that applies restricts keeps its size
// (IEEE 1800-2023 18.4): neither a false guard nor a constraint on the array of
// another object resizes it.
module t;
  class Item;
    rand byte data[];
    function new(int n); data = new[n]; endfunction
  endclass

  class Own;
    rand int data[];
    rand bit [3:0] q[$];
    rand bit en;
    constraint c {
      if (en) data.size() == 4;
      !en -> q.size() == 6;
    }
  endclass

  class Nested;
    rand bit [3:0] q[$];
    rand bit en, k;
    constraint c {
      if (k) { if (en) q.size() == 4; else soft q.size() == 5; }
    }
  endclass

  // One branch or the other always applies.
  class Both;
    rand bit [3:0] q[$];
    rand bit en;
    constraint c { if (en) q.size() == 4; else q.size() == 5; }
  endclass

  class Objects;
    rand Item items[3];
    int sel = 1;
    constraint c {
      items[sel].data.size() == 7;
      foreach (items[i]) if (i == 2) items[i].data.size() == 1;
    }
  endclass

  Own own = new;
  Nested nested = new;
  Both both = new;
  Objects objects = new;
  int bad = 0, on = 0;
  initial begin
    repeat (64) begin
      own.data = new[2];
      own.q = {1, 2, 3};
      if (!own.randomize()) bad++;
      if (own.data.size() != (own.en ? 4 : 2)) bad++;
      if (own.q.size() != (own.en ? 3 : 6)) bad++;
      on += own.en;
      nested.q = {1, 2};
      if (!nested.randomize()) bad++;
      if (nested.q.size() != (!nested.k ? 2 : nested.en ? 4 : 5)) bad++;
      both.q = {};
      if (!both.randomize() || both.q.size() != (both.en ? 4 : 5)) bad++;
    end
    // The guard itself is as likely true as false.
    $display("bad %0d, both guards %0d", bad, on > 8 && on < 56);
    foreach (objects.items[i]) objects.items[i] = new(i + 2);
    repeat (2) begin
      if (!objects.randomize()) $display("failed");
      $display("sizes %0d %0d %0d", objects.items[0].data.size(),
               objects.items[1].data.size(), objects.items[2].data.size());
      objects.sel = 0;
      objects.items[1] = new(3);
    end
  end
endmodule

// CHECK: bad 0, both guards 1
// CHECK-NEXT: sizes 2 7 1
// CHECK-NEXT: sizes 7 3 1
