// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A rand handle to the object that randomize() is called on names the same
// variables, and the hooks of the object run once
// (IEEE 1800-2023 18.4, 18.5.8, 18.6.2).
module top;
  class Node;
    rand bit [3:0] v;
    rand Node n;
    constraint a { v > 4; }
    constraint s { soft v == 9; }
    function void pre_randomize(); $write("pre "); endfunction
    function void post_randomize(); $write("post "); endfunction
  endclass
  Node node = new;
  initial begin
    node.n = node;
    // CHECK: pre post 1 9
    $write("%0d ", node.randomize());
    $display("%0d", node.v);
    // CHECK-NEXT: pre post 1 6
    $write("%0d ", node.randomize() with { n.v == 6; });
    $display("%0d", node.v);
    // CHECK-NEXT: pre 0 6
    $write("%0d ", node.randomize() with { n.v == v + 1; });
    $display("%0d", node.v);
    // CHECK-NEXT: pre post 1 5
    $write("%0d ", node.randomize() with { disable soft n.v; v < 6; });
    $display("%0d", node.v);
  end
endmodule
