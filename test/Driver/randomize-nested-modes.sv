// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 18.5.8 and 18.8. Each constrained field of the two children is
// active, kept with a legal or an illegal value, or absent with its child. The
// result, the values and the state of the generator follow from the modes.
module top;
  typedef enum bit [3:0] {A = 2, B = 5, C = 9} letter_t;
  typedef struct packed {
    bit [3:0] low, high;
  } pair_t;
  class Child;
    rand int x;
    rand letter_t letter;
    rand pair_t pair;
    constraint c {
      x == 7;
      letter == B;
      pair.low == 3;
    }
  endclass
  class Parent;
    rand Child left = new, right = new;
  endclass
  Parent p = new;
  string before_draw, after_draw;

  function void show(string name);
    int ok;
    p.set_randstate(before_draw);
    ok = p.randomize();
    $write("%s %0d", name, ok);
    if (p.left != null)
      $write(" left %0d %0d %0d", p.left.x, p.left.letter, p.left.pair.low);
    if (p.right != null)
      $write(" right %0d %0d %0d", p.right.x, p.right.letter, p.right.pair.low);
    $display(" same %b", p.get_randstate() == after_draw);
  endfunction

  initial begin
    before_draw = p.get_randstate();
    void'(p.randomize());
    after_draw = p.get_randstate();
    // CHECK: active 1 left 7 5 3 right 7 5 3 same 1
    show("active");
    p.left.x.rand_mode(0);
    p.right.pair.rand_mode(0);
    // CHECK: legal 1 left 7 5 3 right 7 5 3 same 1
    show("legal");
    p.left.x = 8;
    p.right.x = 1;
    // CHECK: illegal 0 left 8 5 3 right 1 5 3
    show("illegal");
    p.left = null;
    // CHECK: absent 1 right 7 5 3
    show("absent");
    p.right.pair.low = 4;
    // CHECK: absent illegal 0 right 7 5 4
    show("absent illegal");
    p.right = null;
    // CHECK: none 1 same
    show("none");
  end
endmodule
