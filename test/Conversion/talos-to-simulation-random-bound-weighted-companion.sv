// REQUIRES: compiled-sampler
// RUN: talos --std=1800-2023 -emit-talos %s -o %t
// RUN: not talos-opt %t '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s

// The exact sampler currently requires a candidate endpoint to be bound
// independently of the weighted target (IEEE 1800-2023 18.5.3).
class Item;
  rand bit [3:0] limit, value;
  constraint weights {
    limit dist {1 := 1, 3 := 1};
    value dist {[0:limit] := 1};
  }
endclass
module top;
  Item item = new;
  initial void'(item.randomize());
endmodule

// CHECK: dist bound reads a distributed variable or a variable ordered outside the target's solve layer
