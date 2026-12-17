// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.17: each event of an unpacked struct or array declared
// without an initial value is a new synchronization object. The logic member
// takes bits 0-3, so the events do not start on a byte boundary.

module top;
  typedef struct { logic [3:0] k; event e[3]; } item_t;
  event seen[$];

  task automatic run(int n);
    item_t item;
    item_t items[2];
    seen.push_back(item.e[0]);
    $display("k %b %0d", item.k, n);
    $display("distinct %0d %0d %0d", item.e[0] != item.e[1],
             item.e[1] != item.e[2], items[0].e[2] != items[1].e[2]);
    $display("null %0d", item.e[2] == null || items[1].e[0] == null);
    fork
      begin @(item.e[1]); $display("woken %0d", n); end
    join_none
    #1 -> item.e[1];
    #1;
  endtask

  initial begin
    run(1);
    run(2);
    $display("calls distinct %0d", seen[0] != seen[1]);
  end
endmodule

// CHECK: k xxxx 1
// CHECK-NEXT: distinct 1 1 1
// CHECK-NEXT: null 0
// CHECK-NEXT: woken 1
// CHECK-NEXT: k xxxx 2
// CHECK-NEXT: distinct 1 1 1
// CHECK-NEXT: null 0
// CHECK-NEXT: woken 2
// CHECK-NEXT: calls distinct 1
