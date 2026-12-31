// RUN: talos -O0 %s -o %t && env TALOS_RT_GC_THRESHOLD=4096 %t | FileCheck %s
// RUN: talos -O3 %s -o %t && env TALOS_RT_GC_THRESHOLD=4096 %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && env TALOS_RT_GC_THRESHOLD=4096 %t | FileCheck %s

// Expired sampled property snapshots do not keep discarded objects alive,
// while valid samples and cached container copies survive collection (8.29,
// 16.5.1).
// CHECK: tick=0 past_link=0 past_q=0
// CHECK-NEXT: expired_unread=0
// CHECK-NEXT: tick=1 past_link=1 past_q=1
// CHECK-NEXT: expired_read=0
// CHECK-NEXT: tick=2 past_link=1 past_q=1
// CHECK-NEXT: tick=3 past_link=0 past_q=1
// CHECK-NEXT: tick=4 past_link=0 past_q=2
class Node;
  Node link;
  int q[$];
  int x;
endclass

module top;
  Node h, t;
  bit clk;
  int tick;
  weak_reference #(Node) w_unread, w_read;

  function automatic int has_link();
    if (h == null)
      return 0;
    return int'(h.link != null);
  endfunction

  function automatic int q_len();
    if (h == null)
      return 0;
    return h.q.size();
  endfunction

  always @(posedge clk) begin
    $display("tick=%0d past_link=%0d past_q=%0d", tick, $past(has_link()),
             $past(q_len()));
    tick++;
  end

  task automatic churn();
    Node junk;
    for (int i = 0; i < 128; i++)
      junk = new;
  endtask

  initial begin
    t = new;
    h = new;
    h.link = t;
    h.q.push_back(10);

    // Same-step GC before the clock reads the unread sample must keep t.
    #1;
    h.link = null;
    t = null;
    churn();
    clk = 1;
    #1;
    clk = 0;

    // Clear a second target without any read during its step; after time
    // advances, collection reclaims it.
    #1;
    t = new;
    h.link = t;
    w_unread = new(t);
    #1;
    h.link = null;
    t = null;
    #1;
    churn();
    $display("expired_unread=%0d", int'(w_unread.get() != null));

    // Materialize a sample on tick 1, collect in the same step, then advance
    // time and collect: the materialized image's target is reclaimed while
    // h.q's cached Preponed copy survives for a subsequent mutation.
    #1;
    t = new;
    h.link = t;
    w_read = new(t);
    #1;
    h.link = null;
    t = null;
    clk = 1;
    #0;
    churn();
    #1;
    clk = 0;
    churn();
    $display("expired_read=%0d", int'(w_read.get() != null));

    // Mutate h.q in this step; tick 2 must sample the cached Preponed copy (1),
    // and tick 3 must see past_q=1 while tick 4 sees the mutated length (2).
    h.q.push_back(20);
    clk = 1;
    #1;
    clk = 0;
    #1;
    clk = 1;
    #1;
    clk = 0;
    #1;
    clk = 1;
    #1;
    clk = 0;
  end
endmodule
