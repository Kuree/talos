// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A constraint of a random object that another random object contains calls the
// methods of its own object, and `this` in it is that object (IEEE 1800-2023
// 8.11, 18.4, 18.5.8, 18.5.11).
module top;
  class Base;
    int id = 3;
    virtual function int number(int k); return id + k; endfunction
  endclass
  class Leaf extends Base;
    rand int inlined, looped, passed, chained, defaulted;
    constraint c {
      inlined == number(1);
      looped == sum(4);
      passed == identity(this);
      chained == self().number(0);
      defaulted == sum();
    }
    virtual function int number(int k); return id * 10 + k; endfunction
    function automatic int sum(int count = id + 1);
      int total;
      for (int i = 0; i < count; i++) total += id;
      return total;
    endfunction
    function int identity(Base object);
      return object == null ? -1 : object.id;
    endfunction
    function Base self(); return this; endfunction
    function void show(string name);
      $display("%s %0d %0d %0d %0d %0d", name, inlined, looped, passed,
               chained, defaulted);
    endfunction
  endclass
  class Middle;
    int id = 1000;
    rand Leaf leaf = new;
    rand int copy;
    constraint c { copy == number(2); }
    function int number(int k); return id + k; endfunction
  endclass
  class Outer;
    int id = 5000;
    rand Leaf first = new, second = new, missing;
    rand Middle middle = new;
    rand int copy;
    constraint c { copy == number(3); }
    function int number(int k); return id + k; endfunction
  endclass
  initial begin
    static Outer outer = new;
    outer.second.id = 4;
    outer.middle.leaf.id = 5;
    // CHECK: 1 5003 1002
    $display("%0d %0d %0d", outer.randomize(), outer.copy, outer.middle.copy);
    // CHECK-NEXT: first 31 12 3 30 12
    outer.first.show("first");
    // CHECK-NEXT: second 41 16 4 40 20
    outer.second.show("second");
    // CHECK-NEXT: middle 51 20 5 50 30
    outer.middle.leaf.show("middle");
    $finish(0);
  end
endmodule
