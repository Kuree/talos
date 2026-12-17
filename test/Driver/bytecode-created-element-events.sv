// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.17, 7.8.7: each event of an associative array entry or
// queue element that a write creates is a new one, whether the write goes
// through an assignment, an argument or a reference. An entry of an array with
// a user-specified default starts from that default instead (7.9.11).

// CHECK: ref 5 new
// CHECK-NEXT: output 4 new
// CHECK-NEXT: inout 7 new
// CHECK-NEXT: inout entry 7 new
// CHECK-NEXT: slice 6 new
// CHECK-NEXT: queue member 3 new
// CHECK-NEXT: queue output 4 new
// CHECK-NEXT: nested queue 3 new
// CHECK-NEXT: class queue 3 new
// CHECK-NEXT: default 6 9 1
// CHECK-NEXT: default 5 2 1
// CHECK-NEXT: default output 4 9 1
// CHECK-NEXT: hits=2
// CHECK-NOT: {{.}}
module top;
  typedef struct { int k = 6; event e; int values[3]; } item_t;
  typedef struct { int k; int m; event e; } plain_t;
  class holder;
    item_t queue[$];
  endclass
  event first, shared;
  item_t items[int], queue[$], nested[int][$];
  plain_t plain[int];
  holder object = new;
  int hits;

  function automatic void set(ref int k); k = 5; endfunction
  function automatic void get(output int k); k = 4; endfunction
  function automatic void bump(inout int k); k++; endfunction
  function automatic void update(inout item_t item); item.k++; endfunction
  function string kind(event e);
    return e == null ? "null" : e == first || e == shared ? "shared" : "new";
  endfunction

  initial begin
    set(items[1].k);
    $display("ref %0d %s", items[1].k, kind(items[1].e));
    get(items[2].k);
    $display("output %0d %s", items[2].k, kind(items[2].e));
    bump(items[3].k);
    $display("inout %0d %s", items[3].k, kind(items[3].e));
    update(items[4]);
    $display("inout entry %0d %s", items[4].k, kind(items[4].e));
    items[5].values[1:2] = '{3, 4};
    $display("slice %0d %s", items[5].k, kind(items[5].e));
    queue[0].k = 3;
    $display("queue member %0d %s", queue[0].k, kind(queue[0].e));
    get(queue[1].k);
    $display("queue output %0d %s", queue[1].k, kind(queue[1].e));
    nested[1][0].k = 3;
    $display("nested queue %0d %s", nested[1][0].k, kind(nested[1][0].e));
    object.queue[0].k = 3;
    $display("class queue %0d %s", object.queue[0].k, kind(object.queue[0].e));
    plain = '{default: plain_t'{k: 5, m: 9, e: shared}};
    plain[1].k++;
    $display("default %0d %0d %0d", plain[1].k, plain[1].m,
             plain[1].e == shared);
    plain[2].m = 2;
    $display("default %0d %0d %0d", plain[2].k, plain[2].m,
             plain[2].e == shared);
    get(plain[3].k);
    $display("default output %0d %0d %0d", plain[3].k, plain[3].m,
             plain[3].e == shared);
    fork
      @(items[1].e) hits++;
      @(queue[1].e) hits++;
    join_none
    #1 -> items[1].e;
    -> queue[1].e;
    #1 $display("hits=%0d", hits);
    $finish(0);
  end
endmodule
