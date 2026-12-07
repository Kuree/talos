// RUN: not talos --std=1800-2023 -emit-sim %s 2>&1 | FileCheck %s
// REQUIRES: compiled-sampler

// A multi-field element class needs a joint object plan (18.4,
// lrm-2023.txt:34411–34429).
// CHECK: error: random dynamic container elements must be packed integral values

class Item;
  rand int first;
  rand int second;
endclass

class List;
  rand Item items[];
  constraint values {
    foreach (items[i]) items[i].first == items[i].second;
  }
endclass

module top;
  List fixture = new;
  initial void'(fixture.randomize());
endmodule
