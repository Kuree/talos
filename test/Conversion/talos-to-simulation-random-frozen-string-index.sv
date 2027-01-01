// RUN: talos --std=1800-2023 -emit-talos %s -o - | talos-opt '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// An associative array may have a string literal index, and a property
// omitted from randomize(x) is state (IEEE 1800-2023 7.8.2, 18.11).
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
