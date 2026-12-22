// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// dist and disable soft of a variable of a contained object that is null, where
// the class of the object is extended, are excluded by a guard. Without one,
// dist makes randomize() return 0 (IEEE 1800-2023 18.5.3, 18.5.12, 18.5.13.2).
module top;
  class Item;
    rand bit [3:0] v;
    constraint s { soft v == 9; }
  endclass
  class Low extends Item;
    constraint l { v < 12; }
  endclass
  class Guarded;
    rand Item a;
    rand Item m[2];
    constraint c {
      a != null -> a.v dist {3 := 1, 5 := 3};
      if (m[1] != null) disable soft m[1].v;
      if (m[1] != null) m[1].v dist {[4:7] :/ 1};
    }
  endclass
  class Plain;
    rand Item a;
    constraint c { a.v dist {3 := 1, 5 := 3}; }
  endclass
  Guarded g = new;
  Plain p = new;
  Low low = new;
  initial begin
    // CHECK: 1 0
    $write("%0d ", g.randomize());
    $display("%0d", p.randomize());
    g.a = low;
    g.m[1] = new;
    p.a = low;
    // CHECK-NEXT: 1 1 1
    $write("%0d ", g.randomize());
    $display("%0d %0d", low.v inside {3, 5}, g.m[1].v inside {[4:7]});
    // CHECK-NEXT: 1 1
    $write("%0d ", p.randomize());
    $display("%0d", low.v inside {3, 5});
  end
endmodule
