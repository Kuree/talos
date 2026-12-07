// RUN: %split-file %s %t
// RUN: %talos --std=1800-2023 -emit-talos %t/wide.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=WIDE
// RUN: %talos --std=1800-2023 -emit-talos %t/soft.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=SOFT
// RUN: %talos --std=1800-2023 -emit-talos %t/none.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: %talos --std=1800-2023 -emit-talos %t/xz.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=XZ
// RUN: %talos --std=1800-2023 -emit-talos %t/scalar.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=SCALAR
// RUN: %talos --std=1800-2023 -emit-talos %t/nonpacked.sv | not talos-opt --talos-sim-prepare 2>&1 | FileCheck %s --check-prefix=NONPACKED
// REQUIRES: compiled-sampler

// IEEE 1800-2023 18.4, 18.5.8 (lrm-2023.txt:34403–34405,35141–35157).
// Resizing constrained elements and constraints that couple existing entries
// require a bounded shadow in this executable planner. Independent reads of
// the existing entries are covered by random-retained-dynamic-size.sv.
// WIDE: error: the size() bound 4294967295
// SOFT: error: the size() bound 4294967295
// NONE: error: constraints on the elements of a random dynamic array or queue require an always-active hard constraint
// XZ: error: the size() bound 2147483647
// SCALAR: error: constraints on the elements of a random dynamic array or queue require an always-active hard constraint
// NONPACKED-COUNT-2: error: random dynamic container elements must be packed integral values

//--- wide.sv
class A;
  rand bit [31:0] len;
  rand bit [7:0] payload[];
  constraint c { payload.size() == len; foreach (payload[i]) payload[i] < 8'd9; }
endclass
module top; A o = new; initial void'(o.randomize()); endmodule

//--- soft.sv
class A;
  rand bit [31:0] len;
  rand bit [7:0] payload[];
  constraint c { soft len < 8'd10; payload.size() == len; foreach (payload[i]) payload[i] < 8'd9; }
endclass
module top; A o = new; initial void'(o.randomize()); endmodule

//--- none.sv
class A;
  rand bit [7:0] payload[];
  constraint c { foreach (payload[i]) if (i < 3) payload[i] < payload[i + 1]; }
endclass
module top; A o = new; initial void'(o.randomize()); endmodule

//--- scalar.sv
class A;
  rand bit [7:0] payload[];
  rand bit [7:0] token;
  constraint c { foreach (payload[i]) payload[i] == token; }
endclass
module top; A o = new; initial void'(o.randomize()); endmodule

//--- nonpacked.sv
class Item;
  rand int first;
  rand int second;
endclass
class A;
  rand Item objects[];
endclass
class B;
  rand bit [7:0] nested[][];
endclass
module top;
  A a = new;
  B b = new;
  initial begin
    void'(a.randomize());
    void'(b.randomize());
  end
endmodule

//--- xz.sv
class A;
  rand logic [7:0] len;
  rand bit [7:0] payload[];
  constraint c { len inside {[4:6]}; payload.size() == int'(len); foreach (payload[i]) payload[i] < 8'd9; }
endclass
module top; A o = new; initial void'(o.randomize()); endmodule

