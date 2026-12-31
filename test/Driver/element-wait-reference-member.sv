// RUN: talos -O3 --top=top %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --top=top %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A write of one member through a reference wakes the blocks that wait for
// this element, also after the queue has moved it (IEEE 1800-2023 7.10.3,
// 9.2.2.2.1, 13.5.2).
module top;
  typedef struct {
    logic [7:0] a;
    logic [7:0] b;
  } pair_t;
  pair_t q[$] = '{'{1, 2}, '{3, 4}, '{5, 6}};
  pair_t m[int] = '{7: '{8, 9}};
  logic [7:0] first, second, key;
  always_comb first = q[0].a;
  always_comb second = q[1].a;
  always_comb key = m[7].a;

  task automatic set(ref pair_t r, input logic [7:0] v);
    r.b = v + 1;
    #1 r.a = v;
  endtask

  initial begin
    // CHECK: 1 3 8
    #1 $display("%0d %0d %0d", first, second, key);
    set(q[1], 20);
    // CHECK-NEXT: 1 20 8
    #1 $display("%0d %0d %0d", first, second, key);
    set(m[7], 30);
    // CHECK-NEXT: 1 20 30
    #1 $display("%0d %0d %0d", first, second, key);
    fork
      set(q[1], 8'hx);
      void'(q.pop_front());
    join
    // CHECK-NEXT: x 5 30
    #1 $display("%0d %0d %0d", first, second, key);
    $finish;
  end
endmodule
