// RUN: %split-file %s %t
// RUN: not talos --std=1800-2023 -emit-sim %t/expression.sv 2>&1 | FileCheck %s --check-prefix=EXPR
// RUN: not talos --std=1800-2023 -emit-sim %t/cyclic.sv 2>&1 | FileCheck %s --check-prefix=CYCLIC
// REQUIRES: compiled-sampler

// The executable sequence plan covers direct integral variables in regular
// solves. Unsupported candidate shapes are diagnosed (11.4.13 and 18.12,
// lrm-2023.txt:18602–18625,36575–36582).
// EXPR: error: state sequence membership requires a direct integral random variable and integral sequence elements
// CYCLIC: error: state sequence membership is not supported in staged function or randc plans

//--- expression.sv
module top;
  int values[$] = {2};
  int selected;
  initial void'(std::randomize(selected) with { (selected + 1) inside {values}; });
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
