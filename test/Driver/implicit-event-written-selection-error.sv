// RUN: not talos %s -o %t.exe 2>&1 | FileCheck %s

// The linked list has no finite set of candidates that a wait can name
// without executing the loop (9.4.2.2).

class item;
  int f;
  item next;
endclass

module top;
  item list;
  int y3;
  // CHECK: implicit-event-written-selection-error.sv":[[#@LINE+1]]:{{.*}}implicit event dependency cannot be materialized at its wait
  always @* begin
    y3 = 0;
    for (item i = list; i != null; i = i.next) y3 += i.f;
  end
endmodule
