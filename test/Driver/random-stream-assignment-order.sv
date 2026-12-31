// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The initialization RNG of every instance starts from the default seed, so
// the processes of both instances draw the same values, whatever the order in
// which the ports and the assignment run at time zero (IEEE 1800-2023 4.9.1,
// 18.14.1).
module draws(input int trigger, output int value);
  int first;
  initial first = $urandom;
  function int draw(input int unused);
    return $urandom;
  endfunction
  assign value = draw(trigger);
endmodule

module top;
  int n[2], a, b;
  draws x(n[0], a);
  draws y(n[1], b);
  initial begin
    #1 $display("%b %b", x.first == y.first, a == b);
    n = '{1, 1};
    #1 $display("%b", a == b);
  end
endmodule

// CHECK: 1 1
// CHECK-NEXT: 1
