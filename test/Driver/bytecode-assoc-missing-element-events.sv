// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 Table 7-1, 7.8.6, 7.10.2.5: the events of an associative
// array entry that does not exist, and of what a pop of an empty queue
// returns, are null events next to the declared initial values of the other
// members. A write to one member allocates the entry with new events (7.8.7).

// CHECK: struct 1 6 string key 1 nested 1 9
// CHECK-NEXT: array 1 1 whole 1 1 6
// CHECK-NEXT: popped 1 6 1 6
// CHECK-NEXT: allocated 0 2 0 3
// CHECK-NEXT: hits=0
// CHECK-NEXT: end hits=1
// CHECK-NOT: {{.}}
module top;
  typedef struct { int k = 6; event e; event pair[2]; } item_t;
  typedef struct { item_t item; int z = 9; } outer_t;
  event first;
  item_t items[int], named[string], queue[$], one;
  outer_t nested[int];
  event pairs[int][2];
  int hits = 0;

  always @(first) hits++;

  initial begin
    #1;
    $display("struct %0d %0d string key %0d nested %0d %0d",
             items[3].e == null, items[3].k, named["a"].pair[1] == null,
             nested[1].item.e == null, nested[1].z);
    one = items[4];
    $display("array %0d %0d whole %0d %0d %0d", pairs[5][0] == null,
             pairs[5][1] == null, one.e == null, one.pair[1] == null, one.k);
    one = queue.pop_back();
    $write("popped %0d %0d", one.e == null, one.k);
    one = queue.pop_front();
    $display(" %0d %0d", one.pair[0] == null, one.k);
    items[7].k = 2;
    items[8].k = 3;
    $display("allocated %0d %0d %0d %0d", items[7].e == null, items[7].k,
             items[8].e == null || items[8].e == first ||
             items[8].e == items[7].e, items[8].k);
    -> items[3].e;
    -> pairs[5][1];
    #1 $display("hits=%0d", hits);
    fork
      @(items[3].e) $display("BAD missing entry");
    join_none
    #1 -> first;
    -> items[8].e;
    #1 $display("end hits=%0d", hits);
    $finish(0);
  end
endmodule
