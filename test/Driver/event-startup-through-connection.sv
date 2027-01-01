// RUN: talos -O3 --top=top --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --top=choice %s -o %t && %t | FileCheck %s --check-prefix=IF
// RUN: talos -O3 --top=saved %s -o %t && %t | FileCheck %s --check-prefix=SAVED

// The two net drivers cannot run together. The variable assignment has
// to run between them before the wait selects an event (4.9.1, 15.5.5.1).
module top;
  int a = 3;
  event e[4];
  wire integer w;
  int p, index, hit;
  wire [2:0] n;
  assign w = a + 1;
  assign p = w;
  assign (pull1, pull0) n = p - 1;
  assign index = n - 1;

  initial begin
    @(e[index]);
    hit = $time;
  end
  initial begin
    for (int i = 0; i < 4; i++) begin
      #10 ->e[i];
    end
    // CHECK: hit 30
    #1 $display("hit %0d", hit);
  end
endmodule

// The condition selects the event. Neither event needs a mutable handle
// (9.4.2, 15.5.2). The assignment to w runs before the initial, while
// always_comb runs after it starts (4.7, 4.9.1, 9.2.2.2).
module choice;
  event a, b;
  int raw = 3;
  wire integer w;
  assign w = raw + 1;
  int x, hit;
  always_comb x = w + 2;

  initial begin
    if (w == 4) @(a);
    else @(b);
    hit = $time;
  end
  initial begin
    #5 ->b;
    #5 ->a;
    // IF: hit 10 x 6
    #1 $display("hit %0d x %0d", hit, x);
  end
endmodule

// The class task reads the index at time zero and waits for the event
// later, when the value is only in the queue (4.9.1, 7.10, 15.5.5.1).
module saved;
  event e[4];
  int raw = 3, x, hit;
  wire integer w;
  int index;
  assign w = raw + 1;
  assign index = w - 2;
  always_comb x = index + w;

  class waiter;
    int q[$];
    task run();
      q.push_back(index);
      #5 @(e[q.pop_front()]);
      hit = $time;
    endtask
  endclass
  initial begin
    automatic waiter c = new;
    c.run();
  end
  initial begin
    for (int i = 0; i < 4; i++) begin
      #10 ->e[i];
    end
    // SAVED: hit 30 6
    #1 $display("hit %0d %0d", hit, x);
  end
endmodule
