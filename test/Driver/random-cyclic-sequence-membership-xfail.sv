// XFAIL: *
// REQUIRES: compiled-sampler
// RUN: talos --std=1800-2023 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Membership of a randc variable in a state container is parked for 0.4.0.
// IEEE 1800-2023 11.4.13 and 18.4, lrm-2023.txt:18602–18610,34526–34533.
class Cyclic;
  randc bit [2:0] value;
  int domain[$] = '{3};
  constraint member { value inside {domain}; }
endclass

module top;
  Cyclic cyclic = new;
  bit result;
  initial begin
    result = cyclic.randomize();
    $display("cyclic=%0b value=%0d", result, cyclic.value);
  end
endmodule

// CHECK: cyclic=1 value=3
