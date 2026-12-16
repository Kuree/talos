// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 13.5.2: a wait or event control in a method
// on a member or element of a ref argument wakes when the caller's variable
// changes there.

typedef struct { int a; int b; } s_t;

class K;
  task member(ref s_t r);
    wait (r.b == 5) $display("%0t member r.b=%0d", $time, r.b);
  endtask
  task element(ref int r[4]);
    wait (r[2] == 5) $display("%0t element r[2]=%0d", $time, r[2]);
  endtask
  task queue_element(ref int q[$]);
    @(q[1]) $display("%0t queue element q[1]=%0d", $time, q[1]);
  endtask
endclass

module top;
  s_t v;
  int a[4];
  int q[$] = '{0, 0};
  K k = new;
  initial begin
    fork
      k.member(v);
      k.element(a);
      k.queue_element(q);
    join_none
    #1 v.a = 5;
    #1 v.b = 5;
    #1 a[1] = 5;
    #1 a[2] = 5;
    #1 q[0] = 3;
    #1 q[1] = 4;
    #1 $display("%0t end", $time);
  end
endmodule

// CHECK: 2 member r.b=5
// CHECK-NEXT: 4 element r[2]=5
// CHECK-NEXT: 6 queue element q[1]=4
// CHECK-NEXT: 7 end
