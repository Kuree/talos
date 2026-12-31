// REQUIRES: z3
// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 18.5.8 and 18.8. The proposal for x is independent of
// scratch. Replaying the same draw with scratch frozen takes no retries.
module top;
  class Child;
    rand int scratch, x;
    constraint c { x == 7; }
  endclass
  class Parent;
    rand Child child = new;
  endclass
  Parent p = new;
  initial begin
    string before_draw, after_draw;
    int ok;
    before_draw = p.get_randstate();
    ok = p.randomize();
    after_draw = p.get_randstate();
    p.set_randstate(before_draw);
    p.child.scratch = 42;
    p.child.scratch.rand_mode(0);
    p.child.x = 0;
    ok += p.randomize();
    // CHECK: replay 2 42 7 1
    $display("replay %0d %0d %0d %b", ok, p.child.scratch, p.child.x,
             p.get_randstate() == after_draw);

    p.child.x.rand_mode(0);
    before_draw = p.get_randstate();
    ok = p.randomize();
    p.child.x = 8;
    // CHECK: kept 1 0 8
    $display("kept %0d %0d %0d", ok, p.randomize(), p.child.x);
    // CHECK: no draws 1
    $display("no draws %b", before_draw == p.get_randstate());
  end
endmodule
