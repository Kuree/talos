// RUN: not talos %s -o %t.exe 2>&1 | FileCheck %s

// The wait of always @* comes before its statement. Where the statement writes
// a variable of the design that selects the object, or goes from one object to
// the next, the wait cannot tell which object the statement will read, so the
// compiler refuses it (IEEE 1800-2023 9.4.2.2).

class item;
  int f;
  item next;
endclass

module top;
  item queue[$], fixed[2], list;
  int own, chosen, y0, y1, y2, y3;
  // CHECK: implicit-event-written-selection-error.sv":[[#@LINE+1]]:{{.*}}implicit event dependency cannot be materialized at its wait
  always @* begin
    own = 0;
    y0 = queue[own].f;
    own = 1;
  end
  // CHECK: implicit-event-written-selection-error.sv":[[#@LINE+1]]:{{.*}}implicit event dependency cannot be materialized at its wait
  always @* begin
    chosen = own;
    y1 = fixed[chosen].f;
  end
  // CHECK: implicit-event-written-selection-error.sv":[[#@LINE+1]]:{{.*}}implicit event dependency cannot be materialized at its wait
  always @* begin
    y2 = queue[0].f;
    queue[0] = null;
  end
  // CHECK: implicit-event-written-selection-error.sv":[[#@LINE+1]]:{{.*}}implicit event dependency cannot be materialized at its wait
  always @* begin
    y3 = 0;
    for (item i = list; i != null; i = i.next) y3 += i.f;
  end
endmodule
