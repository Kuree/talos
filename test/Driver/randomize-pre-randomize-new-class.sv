// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: not --status=19 %t/native 2>&1 | FileCheck %s

// pre_randomize() may assign the rand handles of its object, before randomize()
// looks at the classes of the objects (IEEE 1800-2023 18.6.2). An assignment of
// an object of another class in the pre_randomize() of a contained object is
// not supported, and stops the simulation.
module top;
  class Item;
    rand bit [3:0] v;
  endclass
  class Seven extends Item;
    constraint c { v == 7; }
  endclass
  class One;
    rand Item item;
    bit plain;
    function void pre_randomize();
      Seven seven = new;
      item = seven;
      if (plain) item = new;
    endfunction
  endclass
  class Many;
    rand Item m[2];
    constraint c { m[0].v < m[1].v; }
    function void pre_randomize();
      Seven seven = new;
      m[0] = new;
      m[1] = seven;
    endfunction
  endclass
  class Outer;
    rand One one = new;
  endclass
  One one = new;
  Many many = new;
  Outer outer = new;
  Seven seven = new;
  initial begin
    // CHECK-DAG: {{^}}1 7
    $write("%0d ", one.randomize());
    $display("%0d", one.item.v);
    // CHECK-DAG: {{^}}array 1 1 7
    $write("array %0d ", many.randomize());
    $display("%0d %0d", many.m[0].v < 7, many.m[1].v);
    outer.one.item = seven;
    // CHECK-DAG: {{^}}same class 1 7
    $write("same class %0d ", outer.randomize());
    $display("%0d", outer.one.item.v);
    outer.one.plain = 1;
    // CHECK-DAG: FATAL: {{.*}}: pre_randomize() of a contained random object changed the class of a random object of the same randomize() call
    void'(outer.randomize());
  end
endmodule
