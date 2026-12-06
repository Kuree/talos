// RUN: talos --std=1800-2023 -emit-talos %s -o - | talos-opt '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// An associative array may have a string literal index, and a property
// omitted from randomize(x) is state (lrm-2023.txt:10189–10194,36492–36497).
module top;
  class C;
    rand bit [3:0] x;
    rand bit [3:0] values[string];
    constraint chosen { x == values["limit"]; }
  endclass

  C c = new;
  initial void'(c.randomize(x));
endmodule

// CHECK: %[[KEY:.*]] = simulation.string.literal "limit"
// CHECK: simulation.assoc.read {{.*}}, %[[KEY]]
