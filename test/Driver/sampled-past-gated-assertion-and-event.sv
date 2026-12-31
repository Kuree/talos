// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.2.3, 16.9.3: a $past gate qualifies the clock at the
// clocking event, including inside concurrent assertions and on named events.
module top;
  bit c, t, en;
  int x, n;
  event ev;
  int ex, en_cnt;

  function automatic bit odd(int v);
    return v[0];
  endfunction

  always #5 c = !c;
  always @(negedge c) x++;
  always @(posedge c) begin
    en = !en;
    n <= n + 1;
    t <= !t;
  end

  assert property (@(t) $past(x, 2, en) == 0)
    $display("AP_EN P %0t", $time);
  else
    $display("AP_EN F %0t", $time);

  assert property (@(t) $past(x, 2, odd(n)) == 0)
    $display("AP_FN P %0t", $time);
  else
    $display("AP_FN F %0t", $time);

  initial repeat (5) begin
    #1 ex++;
    #1 en_cnt++; ->ev;
  end
  always @(ev)
    $display("EV %0t %0d", $time, $past(ex, 1, en_cnt[0]));

  initial #57 $finish(0);
endmodule

// CHECK: EV 2 0
// CHECK: EV 4 1
// CHECK: AP_EN P 5
// CHECK: AP_FN P 5
// CHECK: EV 6 1
// CHECK: EV 8 3
// CHECK: EV 10 3
// CHECK: AP_EN P 45
// CHECK: AP_FN P 45
// CHECK: AP_EN F 55
// CHECK: AP_FN F 55
