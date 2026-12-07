// RUN: %split-file %s %t
// RUN: talos --std=1800-2023 -emit-talos %t/coupled.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=COUPLED
// RUN: talos --std=1800-2023 -emit-talos %t/count.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=COUNT
// RUN: talos --std=1800-2023 -emit-talos %t/objects.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=OBJECTS
// REQUIRES: compiled-sampler

// Live entry plans solve independent packed values at retained keys (18.4
// and 18.5.8, lrm-2023.txt:34423–34426,35141–35157).
// COUPLED: error: constraints over a random associative array are not executable yet outside independent foreach bodies
// COUNT: error: constraints over a random associative array are not executable yet outside independent foreach bodies
// OBJECTS: error: random dynamic container elements must be packed integral values

//--- coupled.sv
class C;
  rand int values[int];
  rand int target;
  constraint both { foreach (values[i]) values[i] == target; }
endclass
module top; C c = new; initial void'(c.randomize()); endmodule

//--- count.sv
class C;
  rand int values[int];
  constraint populated { values.num() == 3; }
endclass
module top; C c = new; initial void'(c.randomize()); endmodule

//--- objects.sv
class Item;
  rand int first;
  rand int second;
endclass
class C;
  rand Item values[int];
endclass
module top; C c = new; initial void'(c.randomize()); endmodule
