// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// Keep changes to the array, index, queue and key set, excluding fields.

class item;
  int f;
  int i;
endclass

module top;
  item fixed[2], queue[$], named[string], index;
  int ix, y[5], n[5];

  always_comb begin
    y[0] = -1;
    if (fixed[ix] != null)
      y[0] = fixed[ix].f;
    n[0]++;
  end
  always @* begin
    y[1] = -1;
    if (index != null && queue.size() > 0)
      y[1] = queue[index.i + 1].f;
    n[1]++;
  end
  always_comb begin
    y[2] = 0;
    foreach (queue[k])
      y[2] += queue[k].f;
    n[2]++;
  end
  always_comb begin
    y[3] = -1;
    if (named.exists("a"))
      y[3] = named["a"].f;
    n[3]++;
  end
  always @* begin
    y[4] = -1;
    if (ix < 2 && fixed[ix] != null)
      y[4] = fixed[ix].f;
    n[4]++;
  end

  task show(string what);
    #1 $display("%s: %0d %0d %0d %0d %0d, runs %0d %0d %0d %0d %0d", what, y[0],
                y[1], y[2], y[3], y[4], n[0], n[1], n[2], n[3], n[4]);
    n = '{default: 0};
  endtask

  initial begin
    // CHECK: start: -1 0 0 -1 0, runs 1 0 1 1 0
    show("start");
    // CHECK-NEXT: fixed: 0 0 0 -1 0, runs 1 0 0 0 1
    fixed[0] = new;
    show("fixed");
    // The static prefix is the whole array.
    // CHECK-NEXT: other: 0 0 0 -1 0, runs 1 0 0 0 1
    fixed[1] = new;
    fixed[1].f = 5;
    show("other");
    // CHECK-NEXT: property: 0 0 0 -1 0, runs 0 0 0 0 0
    fixed[0].f = 3;
    show("property");
    // CHECK-NEXT: index: 5 0 0 -1 5, runs 1 0 0 0 1
    ix = 1;
    show("index");
    // CHECK-NEXT: left: 5 0 0 -1 5, runs 0 0 0 0 0
    fixed[0].f = 4;
    show("left");
    // CHECK-NEXT: selected: 5 0 0 -1 5, runs 0 0 0 0 0
    fixed[1].f = 6;
    show("selected");
    // CHECK-NEXT: outside: -1 0 0 -1 -1, runs 1 0 0 0 1
    ix = 2;
    show("outside");
    // CHECK-NEXT: queue: -1 -1 10 -1 -1, runs 0 1 1 0 0
    queue = '{fixed[0], fixed[1]};
    show("queue");
    // CHECK-NEXT: handle: -1 6 10 -1 -1, runs 0 1 0 0 0
    index = new;
    show("handle");
    // CHECK-NEXT: queued: -1 6 10 -1 -1, runs 0 0 0 0 0
    fixed[1].f = 7;
    show("queued");
    // CHECK-NEXT: field: -1 6 10 -1 -1, runs 0 0 0 0 0
    index.i = -1;
    show("field");
    // CHECK-NEXT: named: -1 6 10 7 -1, runs 0 0 0 1 0
    named["a"] = fixed[1];
    show("named");
    $finish(0);
  end
endmodule
