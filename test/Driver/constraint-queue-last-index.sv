// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// `$` in an index of a queue is the last index of that queue, also where a
// constraint reads an element or a slice of it. A slice of an empty queue is
// empty. An element that does not exist, or a queue that is read through a null
// handle, makes randomize() return 0 unless a guard excludes it
// (IEEE 1800-2023 7.10.1, 18.5.12).
module top;
  class Holder;
    int list[$] = '{2, 5, 7, 9};
  endclass
  class C;
    Holder h, none;
    int q[$] = '{1, 3, 6, 12};
    int empty[$];
    int nested[$][$] = '{'{1, 2}, '{3, 4, 5}};
    int i = 1;
    int mode;
    rand bit [3:0] x;
    rand bit [3:0] a[2];
    function new();
      h = new;
    endfunction
    constraint k {
      (mode == 0) -> x inside {q[1:$]};
      (mode == 1) -> x inside {q[$-1:$]};
      (mode == 2) -> x inside {q[$-i:$-1]};
      (mode == 3) -> x inside {15, empty[0:$]};
      (mode == 4) -> x inside {empty[0:$]};
      (mode == 5) -> x == q[$];
      (mode == 6) -> x == q[1:$].sum() - 10;
      (mode == 7) -> x inside {h.list[2:$]};
      (mode == 8) -> x inside {none.list[2:$]};
      (mode == 9) -> x == empty[$];
      // The same index in two queues, and one queue in an index of another.
      (mode == 10) -> x == nested[$-1][$] + q[$-1] - h.list[$-1];
      (mode == 11) -> x inside {h.list[q[$-3]:$]};
      (mode == 12) -> (none != null && x inside {none.list[0:$]}) || x == 4;
      (mode == 13) -> foreach (a[j]) a[j] inside {q[$-j:$]};
      (mode == 14) -> x dist {q[$] := 1, q[0] := 1};
      mode != 13 -> (a[0] == 0 && a[1] == 0);
    }
  endclass
  // The runtime loop of a constraint over a dynamic array.
  class Loop;
    int q[$] = '{1, 3, 6, 12};
    int d[] = '{0, 0};
    rand bit [3:0] x;
    constraint k { foreach (d[j]) !(x inside {q[$-j:$]}); }
  endclass
  initial begin
    automatic C c = new;
    automatic Loop loop = new;
    bit [15:0] seen, second;
    int passed;
    for (int m = 0; m < 15; m++) begin
      seen = 0;
      second = 0;
      passed = 0;
      c.mode = m;
      repeat (100)
        if (c.randomize()) begin
          passed++;
          seen[m == 13 ? c.a[0] : c.x] = 1;
          second[c.a[1]] = 1;
        end
      $display("%0d: %0d %h %h", m, passed, seen, second);
    end
    seen = 0;
    repeat (400) if (loop.randomize()) seen[loop.x] = 1;
    $display("loop: %h", seen);
  end
endmodule

// CHECK: 0: 100 1048 0001
// CHECK-NEXT: 1: 100 1040 0001
// CHECK-NEXT: 2: 100 0040 0001
// CHECK-NEXT: 3: 100 8000 0001
// CHECK-NEXT: 4: 0 0000 0000
// CHECK-NEXT: 5: 100 1000 0001
// CHECK-NEXT: 6: 100 0800 0001
// CHECK-NEXT: 7: 100 0280 0001
// CHECK-NEXT: 8: 0 0000 0000
// CHECK-NEXT: 9: 0 0000 0000
// CHECK-NEXT: 10: 100 0002 0001
// CHECK-NEXT: 11: 100 02a0 0001
// CHECK-NEXT: 12: 100 0010 0001
// CHECK-NEXT: 13: 100 1000 1040
// CHECK-NEXT: 14: 100 1002 0001
// CHECK-NEXT: loop: efbf
