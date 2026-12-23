// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// IEEE 1800-2023 6.17, 15.5, 23.3.3: a process that waits for an event of the
// port from time zero needs the events that are connected to it by then, which
// the startup order cannot promise for the result of a function.
typedef struct {
  event e;
  int value;
} item_t;

module leaf (input item_t item);
  always @(item.e) $display("event");
endmodule

module top;
  item_t source;
  function automatic item_t pass(item_t argument);
    return argument;
  endfunction
  // CHECK: error: computed event input startup dependency has unresolved call effects
  leaf child(pass(source));
endmodule
