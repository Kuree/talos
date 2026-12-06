// RUN: talos --std=1800-2023 -emit-talos %s -o %t
// RUN: not talos-opt %t '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s

// Every possible override must be side-effect-free (18.5.11,
// lrm-2023.txt:35533–35537).
class Helper;
  virtual function int limit();
    return 3;
  endfunction
endclass

class Effectful extends Helper;
  int count;
  virtual function int limit();
    return ++count;
  endfunction
endclass

class Item;
  rand int value;
  Helper helper;
  constraint c { value == helper.limit(); }
endclass

module top;
  Item item = new;
  Effectful helper = new;
  initial begin
    item.helper = helper;
    void'(item.randomize());
  end
endmodule

// CHECK: constraint helper call requires a checked side-effect-free body for every possible receiver
