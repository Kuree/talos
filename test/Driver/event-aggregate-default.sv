// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 6.17, Table 6-7: an event declared without an initial value
// is a new synchronization object, also each event an unpacked array or
// struct holds, in a class object or an automatic scope, and each time an
// automatic declaration executes. Triggering one wakes only its own waiters.

typedef struct {
  event x;
  int n;
  event y;
} pair_t;

class C;
  event evs[2];
  pair_t p;
endclass

module top;
  C c = new, d = new;
  event saved;

  task automatic loop_events();
    for (int i = 0; i < 2; i++) begin
      event a[2];
      if (i == 0)
        saved = a[0];
      else
        $display("%0t loop differ=%0d", $time, a[0] != saved);
    end
  endtask

  task automatic local_events();
    event a[2];
    pair_t s;
    fork
      begin @(a[1]); $display("%0t local a1", $time); end
      begin @(s.y); $display("%0t local y", $time); end
    join_none
    #1 -> a[0];
    -> s.x;
    #1 -> a[1];
    #1 -> s.y;
    #1;
  endtask

  initial begin @(c.evs[1]); $display("%0t class evs1", $time); end
  initial begin @(c.p.y); $display("%0t class y", $time); end
  initial begin @(d.evs[0]); $display("%0t other evs0", $time); end
  initial begin
    #1 -> c.evs[0];
    -> c.p.x;
    #1 -> c.evs[1];
    #1 -> c.p.y;
    #1 -> d.evs[0];
    #1 loop_events();
    local_events();
    #5 $finish;
  end
endmodule

// CHECK: 2 class evs1
// CHECK-NEXT: 3 class y
// CHECK-NEXT: 4 other evs0
// CHECK-NEXT: 5 loop differ=1
// CHECK-NEXT: 7 local a1
// CHECK-NEXT: 8 local y
