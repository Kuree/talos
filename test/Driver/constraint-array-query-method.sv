// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A constraint may ask for the size of an array that randomize() does not
// change, for the length of a string, or whether a key exists: the array is a
// state variable (IEEE 1800-2023 7.9.1, 7.9.3, 18.3).
module top;
  class Holder;
    int names[string];
    int list[$];
    int dyn[];
    string text;
  endclass
  class Packet;
    rand int y, z;
    rand bit [3:0] w;
    int tab[int];
    int key = 3;
    Holder h;
    constraint sizes {
      y == h.names.num() + h.list.size() * 10 + h.dyn.size() * 100 +
           h.text.len() * 1000;
      z == tab.size();
    }
    constraint keys {
      tab.exists(key) -> w == 7;
      !tab.exists(key) -> w == 2;
    }
  endclass
  Packet p = new;
  int ok, x;
  int outer[$] = '{1, 2, 3};
  initial begin
    p.h = new;
    p.h.names["x"] = 1;
    p.h.list = '{1, 2};
    p.h.dyn = new[3];
    p.h.text = "hello";
    ok = p.randomize();
    // CHECK: 1 5321 0 2
    $display("%0d %0d %0d %0d", ok, p.y, p.z, p.w);
    p.tab[3] = 0;
    ok = p.randomize();
    // CHECK-NEXT: 1 5321 1 7
    $display("%0d %0d %0d %0d", ok, p.y, p.z, p.w);
    ok = p.randomize() with { w == outer.size(); };
    // CHECK-NEXT: 0
    $display("%0d", ok);
    ok = std::randomize(x) with { x == outer.size() + 1; };
    // CHECK-NEXT: 1 4
    $display("%0d %0d", ok, x);
    // A null handle fails the call.
    p.h = null;
    ok = p.randomize();
    // CHECK-NEXT: 0
    $display("%0d", ok);
  end
endmodule
