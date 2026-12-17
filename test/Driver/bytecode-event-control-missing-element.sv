// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 Table 7-1, 15.5.5.2: an event array element that does not
// exist reads as a null event. Triggering one has no effect, and a wait on one
// blocks, next to the other events of its list, instead of ending the
// simulation.

// CHECK: null=1 1 hits=0
// CHECK-NEXT: 2 list
// CHECK-NEXT: 3 element
// CHECK-NEXT: end
// CHECK-NOT: {{.}}
module top;
  event first, other, dyn[], fixed[2];
  int none = 5, hits = 0;

  always @(first) hits++;

  initial begin
    dyn = new[1];
    -> dyn[none];
    -> fixed[none];
    #1 $display("null=%0d %0d hits=%0d", dyn[none] == null,
                fixed[none] == null, hits);
    fork
      @(dyn[none]) $display("BAD missing dynamic array element");
      @(fixed[none]) $display("BAD missing array element");
      @(dyn[none] or other) $display("%0t list", $time);
      @(fixed[1]) $display("%0t element", $time);
    join_none
    #1 -> first;
    -> other;
    #1 -> fixed[1];
    #1 $display("end");
    $finish(0);
  end
endmodule
