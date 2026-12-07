// RUN: %talos -O3 --vpi=off -emit-sim %s | FileCheck %s --implicit-check-not=simulation.random.reserve_source

// Object construction initializes the class RNG (IEEE 1800-2023 18.14.1,
// lrm-2023.txt:36835-36840). No code reads that RNG or draws from a source
// process's stream, so startup needs no source-process seed reservations.
// CHECK: simulation.class.alloc
// CHECK: simulation.random.next

module top;
  class Item;
    int field_value = 7;
  endclass
  Item item;
  initial begin
    item = new();
    $display("value=%0d", item.field_value);
    $finish;
  end
endmodule
