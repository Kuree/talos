// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// The references outlive the equal whole assignment. The only change of
// the record is the new queue at time 7 (7.10.3, 9.4.2).
module top;
  typedef struct { int q[$]; int d[]; int a[int]; } record_t;
  record_t s;
  int calls;
  always @* if ($time && s.q.size() + s.d.size() + s.a.num()) begin
    $display("%0d %0d %0d %0d", $time, s.q[0], s.d[0], s.a[0]);
    calls++;
  end
  task automatic change(ref int x);
    #2 x = 9;
  endtask
  initial begin
    s = '{'{1}, '{2}, '{0:3}};
    #1 fork
      change(s.q[0]);
      change(s.d[0]);
      change(s.a[0]);
    join_none
    #1 s = s;
    #2 s.q = '{1};
    #1 s.d = '{2};
    #1 s.a = '{0:3};
    #1 s.q = '{4};
    #1 $display("end %0d %0d %0d %0d", s.q[0], s.d[0], s.a[0], calls);
  end
  // CHECK: 7 4 2 3
  // CHECK-NEXT: end 4 2 3 1
endmodule
