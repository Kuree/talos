// RUN: %split-file %s %t
// RUN: not talos --std=1800-2023 -emit-sim %t/element.sv 2>&1 | FileCheck %s --check-prefix=ELEMENT
// RUN: not talos --std=1800-2023 -emit-sim %t/cyclic.sv 2>&1 | FileCheck %s --check-prefix=CYCLIC
// REQUIRES: compiled-sampler

// The sequence plan covers integral elements in regular solves. Other shapes
// are diagnosed (11.4.13 and 18.12, lrm-2023.txt:18602–18625,36575–36582).
// ELEMENT: error: state sequence membership requires an array that this randomize call does not change, with integral elements
// CYCLIC: error: state sequence membership is not supported in staged function or randc plans

//--- element.sv
module top;
  real values[$] = {2.0};
  int selected;
  initial void'(std::randomize(selected) with { selected inside {values}; });
endmodule

//--- cyclic.sv
module top;
  class C;
    randc int chosen;
    int values[$] = {2};
    constraint choose { chosen inside {values}; }
  endclass
  C c = new;
  initial void'(c.randomize());
endmodule
