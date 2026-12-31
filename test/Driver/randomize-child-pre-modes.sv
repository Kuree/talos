// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 18.6.2, 18.8, 18.9. The hook changes the parent's
// constraint and enum modes for this solve. A failure preserves x.
module top;
  typedef enum bit [2:0] {A=1, B=2} E;
  typedef class Parent;
  class Child;
    Parent owner;
    rand bit y;
    bit conflict, active;
    function void pre_randomize();
      owner.other.constraint_mode(conflict);
      owner.e.rand_mode(active);
    endfunction
  endclass
  class Parent;
    rand Child child = new;
    rand E e;
    rand int x;
    constraint want { x == 7; e == 5; }
    constraint other { x == 3; }
  endclass
  Parent p = new;
  initial begin
    int ok;
    p.child.owner = p;
    p.e = E'(5);
    for (int i = 0; i < 4; i++) begin
      p.x = i;
      p.child.conflict = i == 1;
      p.child.active = i == 2;
      ok = p.randomize();
      $display("ok %0d x %0d e %0d", ok, p.x, p.e);
    end
  end
endmodule
// CHECK: ok 1 x 7 e 5
// CHECK-NEXT: ok 0 x 1 e 5
// CHECK-NEXT: ok 0 x 2 e 5
// CHECK-NEXT: ok 1 x 7 e 5
