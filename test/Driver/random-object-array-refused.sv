// RUN: not talos -emit-sim -DINDEX %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=INDEX
// RUN: not talos -emit-sim -DCLASSES %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=CLASSES
// RUN: not talos -emit-sim -DOBJECTS %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=OBJECTS
// RUN: not talos -emit-sim -DDYNAMIC %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=DYNAMIC

// What randomize() cannot do with arrays of rand handles: a random index, which
// is not legal (IEEE 1800-2023 18.4), too many plans or objects, and objects in
// a dynamic array.
module top;
  class Item;
    rand bit [3:0] v;
    int w;
    constraint k { v > w; }
  endclass
  class Low extends Item;
    constraint s { v < 9; }
  endclass
  class Leaf;
    rand bit [3:0] v;
    int w;
    constraint k { v > w; }
  endclass
  class Holder;
`ifdef INDEX
    rand Leaf m[2];
    rand bit i;
    // INDEX: [[# @LINE + 1]]:{{[0-9]+}}): error: the index of an array of random objects in a constraint cannot depend on a random variable
    constraint c { m[i].v == 3; }
`elsif CLASSES
    // CLASSES: [[# @LINE + 1]]:{{[0-9]+}}): error: randomize() of an array of random objects needs a plan for each combination of the classes of its elements, which are more than 256 here
    rand Item m[6];
`elsif OBJECTS
    // OBJECTS: [[# @LINE + 1]]:{{[0-9]+}}): error: randomize() supports at most 64 random objects in arrays, but this array makes them 100
    rand Leaf m[10][10];
`elsif DYNAMIC
    // DYNAMIC: [[# @LINE + 1]]:{{[0-9]+}}): error: random dynamic container elements must be packed integral values
    rand Leaf m[];
`endif
  endclass
  Holder h = new;
  initial void'(h.randomize());
endmodule
