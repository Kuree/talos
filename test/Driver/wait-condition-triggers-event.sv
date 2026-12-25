// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O2 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O2 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.3, 15.5.1: a condition that triggers an event does not
// read it. Neither condition here depends on what the other one does, and each
// is evaluated for the changes of its own variable only.

module top;
  bit a, b, other;
  event e;
  int first, second, seen;
  function automatic bit one(input bit go);
    first++;
    if (go) -> e;
    return go && other;
  endfunction
  function automatic bit two(input bit go);
    second++;
    if (go) -> e;
    return go && other;
  endfunction
  always @e seen++;
  initial begin wait (one(a)); $display("one"); end
  initial begin wait (two(b)); $display("two"); end
  int one_before, two_before;
  initial begin
    #1 one_before = first;
    two_before = second;
    a = 1;
    #1 $display("two after a: %0d", second - two_before);
    one_before = first;
    b = 1;
    #1 $display("one after b: %0d, triggered %0d", first - one_before, seen > 0);
    $finish;
  end
endmodule

// CHECK: two after a: 0
// CHECK-NEXT: one after b: 0, triggered 1
