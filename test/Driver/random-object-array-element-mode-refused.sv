// RUN: not talos -emit-sim %s -o /dev/null 2>&1 | FileCheck %s

// rand_mode of one element of an array of rand handles has no storage yet
// (IEEE 1800-2023 18.8).
module top;
  class Item;
    rand bit [3:0] v;
  endclass
  class Holder;
    rand Item m[2];
  endclass
  Holder h = new;
  initial begin
    // CHECK: [[# @LINE + 1]]:{{[0-9]+}}): error: selected rand_mode requires a fixed unpacked numeric array
    h.m[1].rand_mode(0);
    void'(h.randomize());
  end
endmodule
