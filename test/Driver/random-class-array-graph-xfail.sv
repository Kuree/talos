// XFAIL: *
// REQUIRES: compiled-sampler
// RUN: talos --std=1800-2023 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Joint solving of retained class array object graphs is parked for 0.4.0.
// IEEE 1800-2023 18.4, lrm-2023.txt:34411–34429.
class Child;
  rand int value;
endclass

class Item;
  rand int number;
  rand Child child = new;
endclass

class Derived extends Item;
  rand int tag;
  constraint fixed_tag { tag == 7; }
endclass

class Batch;
  rand Item items[];
  constraint row {
    foreach (items[i]) {
      items[i].number == 2;
      items[i].child.value == items[i].number + 1;
    }
  }
endclass

module top;
  Batch batch = new;
  Derived item = new;
  Child child;
  bit result;
  initial begin
    child = item.child;
    batch.items = '{item};
    result = batch.randomize();
    $display("result=%0b same=%0b child=%0b values=%0d,%0d,%0d",
             result, batch.items[0] == item, item.child == child,
             item.number, child.value, item.tag);
  end
endmodule

// CHECK: result=1 same=1 child=1 values=2,3,7
