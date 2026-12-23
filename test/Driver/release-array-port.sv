// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// The release of a variable that has a continuous assignment, such as that of
// an input port, shows the value of the assignment again (IEEE 1800-2023
// 10.6.2, 23.3.3.2), also when the variable is a queue, a dynamic array, an
// associative array, a string, a class handle or a structure, and after the
// memory of values that nothing uses has been given back.

class Block;
  int words[];
  function new(int i);
    words = new[1000];
    words[0] = i;
  endfunction
endclass

typedef struct {
  int n;
  int q[$];
} pair_t;

module sub(input var int q[$], input var int d[], input var int a[int],
           input var string s, input var Block b, input var pair_t p,
           input var int i);
  Block other;
  task automatic use_memory();
    for (int k = 0; k < 20000; k++) other = new(k);
  endtask
  task automatic show(string when_);
    $display("%s: %p %p %p %s %0d %p %0d", when_, q, d, a, s, b.words[0], p, i);
  endtask
  Block mine = new(1);
  initial begin
    #1 force q = '{1};
    force d = '{1};
    force a = '{1: 1};
    force s = "forced";
    force b = mine;
    force p = '{1, '{1}};
    force i = 1;
    use_memory();
    #1 show("forced");
    release q;
    release d;
    release a;
    release s;
    release b;
    release p;
    release i;
    #1 show("released");
    // A change beneath the force.
    force q = '{2};
    force s = "again";
    #3 use_memory();
    show("forced again");
    release q;
    release s;
    #1 show("changed");
  end
endmodule

module top;
  int q[$], d[], a[int], i;
  string s;
  Block b;
  pair_t p;
  sub u(q, d, a, s, b, p, i);
  initial begin
    q = '{3, 4};
    d = '{5, 6};
    a = '{7: 8};
    s = $sformatf("ab%0d", i);
    b = new(9);
    p = '{10, '{11, 12}};
    i = 13;
    #4 q.push_back(14);
    s = $sformatf("cd%0d", i);
  end
  // CHECK: forced: '{1} '{1} '{1:1} forced 1 '{n:1, q:'{1}} 1
  // CHECK: released: '{3, 4} '{5, 6} '{7:8} ab0 9 '{n:10, q:'{11, 12}} 13
  // CHECK: forced again: '{2} '{5, 6} '{7:8} again 9 '{n:10, q:'{11, 12}} 13
  // CHECK: changed: '{3, 4, 14} '{5, 6} '{7:8} cd13 9 '{n:10, q:'{11, 12}} 13
endmodule
