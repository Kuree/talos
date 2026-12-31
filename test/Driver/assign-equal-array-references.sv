// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// An assignment of the value that an array has is no event (IEEE 1800-2023
// 9.4.2), also if the array is empty, holds arrays, or has references to its
// elements. The references are outdated all the same (7.10.3, 13.5.2): a
// subroutine that holds one still has the element, and may wait for it.
module top;
  typedef int row_t[$];
  int q[$] = {2, 3}, e[$], none[$];
  row_t x[$] = '{'{1, 2}, '{3}}, y[$] = '{'{1, 2}, '{3}};
  int runs_q, runs_e, runs_x, sum;

  always @* begin sum = q[0]; runs_q++; end
  always @* begin sum = e.size(); runs_e++; end
  always @* begin sum = x[0][1]; runs_x++; end

  task show(string what);
    #1 $display("%s: q %0d e %0d x %0d", what, runs_q, runs_e, runs_x);
    runs_q = 0; runs_e = 0; runs_x = 0;
  endtask

  // Waits for a change of the element from before the assignment to after it.
  task automatic hold(string name, ref int element, input int value);
    fork
      begin @(element) $display("%s woke %0d", name, element); end
      #10 element = value;
    join
    #1 $display("%s holds %0d", name, element);
  endtask

  // Both references name the same row, before and after the assignment.
  task automatic hold_row(ref row_t row, ref int element);
    #10 element = 8;
    #1 $display("row holds %p", row);
    row[1] = 9;
    #1 $display("element holds %0d", element);
  endtask

  initial begin
    show("start");
    e = {}; show("empty literal");
    e = none; show("empty variable");
    e = {1}; show("one");
    e = {}; show("empty again");
    e = {}; show("still empty");
    x = y; show("rows same");
    x = '{'{1, 2}, '{3}}; show("rows literal");
    y[0][1] = 6; show("other rows");
    x = y; show("rows new");
    x = x; show("rows self");
    x[0][1] = 7; show("row element");
    fork hold("queue", q[0], 5); join_none
    #1 q = {2, 3}; show("queue same");
    #10 show("queue held");
    q[0] = 4; show("queue new");
    // Without an assignment the reference still names the element.
    fork hold("live", q[0], 5); join_none
    #1 q[1] = 0; show("live other");
    #10 show("live held");
    fork hold_row(x[0], x[0][1]); join_none
    #1 y = x; x = y; show("nested same");
    #12 show("nested held");
    // Detaching an element by popping while a task waits on it preserves its
    // wait without waking readers of the remaining queue (13.5.2).
    fork hold("popped", q[0], 6); join_none
    #1 void'(q.pop_front()); show("popped");
    #10 show("popped held");
    $display("%p %p", q, x);
    $finish;
  end
endmodule

// CHECK: empty literal: q 0 e 0 x 0
// CHECK-NEXT: empty variable: q 0 e 0 x 0
// CHECK-NEXT: one: q 0 e 1 x 0
// CHECK-NEXT: empty again: q 0 e 1 x 0
// CHECK-NEXT: still empty: q 0 e 0 x 0
// CHECK-NEXT: rows same: q 0 e 0 x 0
// CHECK-NEXT: rows literal: q 0 e 0 x 0
// CHECK-NEXT: other rows: q 0 e 0 x 0
// CHECK-NEXT: rows new: q 0 e 0 x 1
// CHECK-NEXT: rows self: q 0 e 0 x 0
// CHECK-NEXT: row element: q 0 e 0 x 1
// CHECK-NEXT: queue same: q 0 e 0 x 0
// CHECK-NEXT: queue woke 5
// CHECK-NEXT: queue holds 5
// CHECK-NEXT: queue held: q 0 e 0 x 0
// CHECK-NEXT: queue new: q 1 e 0 x 0
// CHECK-NEXT: live other: q 1 e 0 x 0
// CHECK-NEXT: live woke 5
// CHECK-NEXT: live holds 5
// CHECK-NEXT: live held: q 1 e 0 x 0
// CHECK-NEXT: nested same: q 0 e 0 x 0
// CHECK-NEXT: row holds '{1, 8}
// CHECK-NEXT: element holds 9
// CHECK-NEXT: nested held: q 0 e 0 x 0
// CHECK-NEXT: popped: q 1 e 0 x 0
// CHECK-NEXT: popped woke 6
// CHECK-NEXT: popped holds 6
// CHECK-NEXT: popped held: q 0 e 0 x 0
// CHECK-NEXT: '{0} '{'{1, 7}, '{3}}
