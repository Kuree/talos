// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// always_comb waits for the property that it read, also where the wait cannot
// select the object again: a loop or a local variable selected it, or the
// process, or a subroutine that it calls, has assigned what selects it since
// (IEEE 1800-2023 9.2.2.2.1).

class item;
  int f;
  item next;
endclass

module top;
  item first = new, second = new, other = new, queue[$], named[string];
  item held, cleared, dropped;
  int own, y[9], n[9];

  always_comb begin
    y[0] = 0;
    foreach (queue[k]) y[0] += queue[k].f;
    n[0]++;
  end
  always_comb begin
    y[1] = 0;
    for (int k = 0; k < queue.size(); k++) y[1] += queue[k].f;
    n[1]++;
  end
  always_comb begin
    y[2] = 0;
    foreach (named[k]) y[2] += named[k].f;
    n[2]++;
  end
  always_comb begin
    y[3] = 0;
    if (named.exists("a")) y[3] = named["a"].f;
    n[3]++;
  end
  always_comb begin
    y[4] = 0;
    for (item at = first; at != null; at = at.next) y[4] += at.f;
    n[4]++;
  end
  // The index and the handle have another value at the wait.
  always_comb begin
    y[5] = 0;
    own = 0;
    if (queue.size() > 1) y[5] = queue[own].f;
    own = 1;
    n[5]++;
  end
  always_comb begin
    held = first;
    y[6] = held.f;
    held = null;
    n[6]++;
  end
  function automatic void clear();
    cleared = null;
  endfunction
  task drop;
    dropped = null;
  endtask
  always_comb begin
    cleared = first;
    y[7] = cleared.f;
    clear();
    n[7]++;
  end
  always_comb begin
    dropped = first;
    y[8] = dropped.f;
    drop();
    n[8]++;
  end

  task show(string what);
    #1 $display("%s: %p, runs %p", what, y, n);
    n = '{default: 0};
  endtask

  initial begin
    first.next = second;
    queue = '{first, second};
    named["a"] = first;
    named["b"] = second;
    // CHECK: start: '{0, 0, 0, 0, 0, 0, 0, 0, 0}, runs '{1, 1, 1, 1, 1, 1, 1, 1, 1}
    show("start");
    // CHECK-NEXT: first: '{1, 1, 1, 1, 1, 1, 1, 1, 1}, runs '{1, 1, 1, 1, 1, 1, 1, 1, 1}
    first.f = 1;
    show("first");
    // CHECK-NEXT: second: '{11, 11, 11, 1, 11, 1, 1, 1, 1}, runs '{1, 1, 1, 0, 1, 0, 0, 0, 0}
    second.f = 10;
    show("second");
    // CHECK-NEXT: unread: '{11, 11, 11, 1, 11, 1, 1, 1, 1}, runs '{0, 0, 0, 0, 0, 0, 0, 0, 0}
    other.f = 100;
    show("unread");
    // CHECK-NEXT: replaced: '{110, 110, 11, 1, 11, 100, 1, 1, 1}, runs '{1, 1, 0, 0, 0, 1, 0, 0, 0}
    queue[0] = other;
    show("replaced");
    // CHECK-NEXT: left: '{110, 110, 12, 2, 12, 100, 2, 2, 2}, runs '{0, 0, 1, 1, 1, 0, 1, 1, 1}
    first.f = 2;
    show("left");
    $finish(0);
  end
endmodule
