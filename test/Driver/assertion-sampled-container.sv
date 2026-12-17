// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.5.1: a concurrent assertion samples an expression that
// reads a dynamic array in the Preponed region, so the sample sees the
// elements as they are then, also after an element write or a method changed
// them in place. A change at the clock edge is seen at the next edge.

typedef struct {
  int q[$];
} h_t;

module top;
  int a[$] = '{0, 0};
  int b[$] = '{0};
  int c[$] = '{0, 0};
  h_t s;
  bit clk;
  always #5 clk = ~clk;
  assert property (@(posedge clk) a.sum() < 3) else $display("%0t element", $time);
  assert property (@(posedge clk) b.sum() < 3) else $display("%0t push", $time);
  assert property (@(posedge clk) (c.sum() with (item * 2) < 6))
    else $display("%0t with", $time);
  assert property (@(posedge clk) s.q.sum() < 3) else $display("%0t member", $time);
  initial begin
    s.q = '{0};
    #3 a[0] = 3;
    #4 a[0] = 0;
    #6 b.push_back(3);
    #4 b.delete(1);
    #8 c[1] = 3;
    #12 c[1] = 0;
    #6 s.q.push_back(3);
    #4 $finish;
  end
endmodule

// CHECK: 5 element
// CHECK-NEXT: 15 push
// CHECK-NEXT: 35 with
// CHECK-NEXT: 45 member
// CHECK-NOT: {{^[0-9]+ }}
