// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 7.5.1, Table 6-7: new[] gives each element the initializer
// does not provide the default value of its type, a new event for each event
// an element holds. Elements copied from the initializer keep their events.

typedef struct {
  int n;
  event e;
} item_t;

class C;
  item_t items[];
endclass

module top;
  event d[], e[];
  event kept;
  C c = new;

  initial begin
    d = new[2];
    c.items = new[3];
    fork
      begin @(d[1]); $display("%0t d1", $time); end
      begin @(c.items[1].e); $display("%0t items1", $time); end
    join_none
    #1 -> d[0];
    -> c.items[0].e;
    -> c.items[2].e;
    #1 -> d[1];
    #1 -> c.items[1].e;
    #1 begin
      kept = d[0];
      e = new[3](d);
      $display("%0t copied=%0d %0d created=%0d distinct=%0d", $time,
               e[0] == kept, e[1] == d[1], e[2] != null,
               e[2] != e[0] && e[2] != e[1]);
    end
    #5 $finish;
  end
endmodule

// CHECK: 2 d1
// CHECK-NEXT: 3 items1
// CHECK-NEXT: 4 copied=1 1 created=1 distinct=1
