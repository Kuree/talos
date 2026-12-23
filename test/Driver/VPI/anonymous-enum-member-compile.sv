// A structure member may have an anonymous enumerated type with --vpi=full,
// also in a structure declared outside a module (IEEE 1800-2023 6.19, 7.2).

// RUN: talos --vpi=full -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

typedef struct packed {
  enum logic {ZERO, ONE} state;
  struct packed {
    enum logic {ONLY} state;
  } inner;
} record;

module leaf (
    input record item
);
endmodule

module top;
  record item;
  leaf a (item);
  initial begin
    item = '1;
    item.inner = 0;
    // CHECK: ONE ONLY ONE
    #1 $display("%s %s %s", item.state.name(), item.inner.state.name(), a.item.state.name());
    $finish(0);
  end
endmodule
