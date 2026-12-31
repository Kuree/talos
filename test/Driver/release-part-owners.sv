// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// 10.6.1, 10.6.2. A deassign of both fields affects their independent
// assignments only when executed. A released field calls its own driver.
module drive(ref bit [7:0] a, b);
  int calls;
  function automatic bit [7:0] f(); calls++; return $time + 10; endfunction
  initial begin
    assign a = f();
    assign b = $time + 20;
  end
endmodule
module top;
  struct { bit [7:0] a, b; } s;
  bit [7:0] p[-1:-2];
  drive u(s.a, s.b), v(p[-1], p[-2]);
  initial begin
    repeat (2) begin
      #1;
      if ($time > 1) begin
        deassign s;
        deassign p;
      end
      force u.a = 77;
      force v.a = 88;
      #4 release u.a;
      release v.a;
      #1 $display("%0d %0d %0d %0d %0d %0d", s.a, s.b, u.calls,
                  p[-1], p[-2], v.calls);
    end
  end
endmodule

// CHECK: 15 20 2 15 20 2
// CHECK-NEXT: 77 20 2 88 20 2
