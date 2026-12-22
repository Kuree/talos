// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// local:: names a member of the object whose method calls randomize(), also if
// the randomized object has the same member (IEEE 1800-2023 18.7.1).
module top;
  class Node;
    int k = 3;
    int list[4] = '{1, 2, 3, 4};
    rand int y, z;
    Node peer;
    function int get(); return k; endfunction
    function int sum(int count);
      int total = 0;
      for (int i = 0; i < count; i++) total += k;
      return total;
    endfunction
    function void show(string what, int ok);
      $display("%s %0d %0d", what, ok, peer.y);
    endfunction
    function void go();
      peer = new;
      peer.k = 8;
      peer.list[2] = 80;
      z = 77;
      show("property", peer.randomize() with { y == local::k; });
      show("this", peer.randomize() with { y == local::this.k; });
      show("element", peer.randomize() with { y == local::list[2]; });
      show("random", peer.randomize() with { z == 5; y == local::z; });
      show("method", peer.randomize() with { y == local::get(); });
      show("loop", peer.randomize() with { y == local::sum(2); });
      show("this method", peer.randomize() with { y == local::this.get(); });
      // Without local:: they are members of the randomized object.
      show("own", peer.randomize() with { y == k; });
      show("own this", peer.randomize() with { y == this.k; });
      show("own element", peer.randomize() with { y == list[2]; });
      show("own random", peer.randomize() with { z == 5; y == z; });
      show("own method", peer.randomize() with { y == get(); });
      // The name of the randomized object is that object.
      show("object", peer.randomize() with { z == 6; y == local::peer.z; });
      // Here both are one object.
      $display("same %0d %0d", this.randomize() with {
        z == 4; y == local::z + local::k + local::get(); }, y);
    endfunction
  endclass
  class Base;
    int k = 3;
  endclass
  class Item extends Base;
    rand int y;
  endclass
  class User extends Base;
    Item item = new;
    function void go();
      k = 4;
      $display("base %0d %0d", item.randomize() with { y == local::k; },
               item.y);
      $display("base own %0d %0d", item.randomize() with { y == k; }, item.y);
    endfunction
  endclass
  Node node = new;
  User user = new;
  initial begin
    // CHECK: property 1 3
    // CHECK-NEXT: this 1 3
    // CHECK-NEXT: element 1 3
    // CHECK-NEXT: random 1 77
    // CHECK-NEXT: method 1 3
    // CHECK-NEXT: loop 1 6
    // CHECK-NEXT: this method 1 3
    // CHECK-NEXT: own 1 8
    // CHECK-NEXT: own this 1 8
    // CHECK-NEXT: own element 1 80
    // CHECK-NEXT: own random 1 5
    // CHECK-NEXT: own method 1 8
    // CHECK-NEXT: object 1 6
    // CHECK-NEXT: same 1 10
    node.go();
    // CHECK-NEXT: base 1 4
    // CHECK-NEXT: base own 1 3
    user.go();
  end
endmodule
